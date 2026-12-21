/*
 * Copyright (C) 2026 Sebastiano-Florin Bonta
 *
 * This file is part of BontaOS.
 *
 * BontaOS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BontaOS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with BontaOS.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "system_memory_bootstrap_setup.h"
#include "system_memory_types.h"
#include "system_paging.h"
#include "msr.h"
#include "system_memory_bootstrap_allocator.h"
#include "utils.h"
#include "system_log.h"

#define MODULE_TAG u"SYSTEM_MEMORY_BOOTSTRAP_SETUP"

#define SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_SIZE           (16 * 4096)

#define SYSTEM_MEMORY_BOOTSTRAP_KERNEL_BASE_ADDRESS         (0xFFFFFFFF80000000ULL)
#define SYSTEM_MEMORY_BOOTSTRAP_DIRECT_MAP_BASE_ADDRESS     (0xFFFF800000000000ULL)

#define SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_TOP            (0xFFFFFFFFFFFFF000ULL)
#define SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_BASE           (SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_TOP - SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_SIZE)

extern STATUS API HigherHafKernelEntry(VOID);

static VOID API SetPageAttributeTable(VOID);

static VOID API SetNoExecuteFlag(VOID);

static STATUS API SystemMemoryBootstrapFreePages(IN OUT UINT64 *PhysicalAddress);

static VIRTUAL_ADDRESS API SystemMemoryBootstrapPhysicalToVirtual(IN PHYSICAL_ADDRESS PhysicalAddress);

static VOID API SystemMemoryBootstrapSetKernelBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static VOID API SystemMemoryBootstrapSetDirectMappingBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static VOID API SystemMemoryBootstrapSetStackBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static STATUS API SystemMemoryBootstrapMemorySurvey(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation, OUT UINT64 *NumberOfNeededPages);

VOID NORETURN SystemMemoryBootstrapJumpToHigherHalf
(
    SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation,
    UINT64 KernelPhysicalAddress
);

STATUS API SystemMemoryBootstrapSetupHigherHalfKernel(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;
    UINT64 NumberOfPagesNeeded = 0;
    UINT64 KernelStackBasePhysicalAddress = 0;
    UINT64 NumberOfPages = SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_SIZE / PHYSICAL_MEMORY_PAGE_SIZE;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptorRegions = NULL_PTR;
    UINT64 KernelPhysicalAddress = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptor = NULL_PTR;

    if (NULL_PTR == BootstrapInformation)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    SetPageAttributeTable();
    SetNoExecuteFlag();
    SystemMemoryBootstrapSetKernelBaseAddress(BootstrapInformation);
    SystemMemoryBootstrapSetDirectMappingBaseAddress(BootstrapInformation);
    SystemMemoryBootstrapSetStackBaseAddress(BootstrapInformation);

    Status = SystemMemoryBootstrapMemorySurvey(BootstrapInformation, &NumberOfPagesNeeded);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    MemoryDescriptorRegions = (MEMORY_REGION_DESCRIPTOR *)BootstrapInformation->MemoryDescriptorRegions;
    Status = SystemMemoryBootstrapAllocatorInit
    (
        MemoryDescriptorRegions,
        BootstrapInformation->MemoryDescriptorRegionCount,
        NumberOfPagesNeeded
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapAllocatorTake(&BootstrapInformation->PageMapLevel4PhysicalAddress, 1);
    if (E_OK != Status)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }
    MemorySet((VOID *)BootstrapInformation->PageMapLevel4PhysicalAddress, 0U, PHYSICAL_MEMORY_PAGE_SIZE);

    Status = SystemMemoryBootstrapAllocatorTake(&KernelStackBasePhysicalAddress, NumberOfPages);
    if (E_OK != Status)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }
    MemorySet((VOID *)KernelStackBasePhysicalAddress, 0U, PHYSICAL_MEMORY_PAGE_SIZE * NumberOfPages);

    Status = SystemPagingMapPages
    (
        BootstrapInformation->PageMapLevel4PhysicalAddress,
        BootstrapInformation->StackBaseAddress,
        KernelStackBasePhysicalAddress,
        NumberOfPages,
        SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED,
        MemoryCacheWriteBack,
        &SystemMemoryBootstrapAllocatorTake,
        &SystemMemoryBootstrapFreePages,
        &SystemMemoryBootstrapPhysicalToVirtual
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    /* Higher Half Direct Map */
    for (UINT64 DescriptorIndex = 0; DescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; DescriptorIndex ++)
    {
        MemoryDescriptor = &MemoryDescriptorRegions[DescriptorIndex];
        if ((MemoryUsable == MemoryDescriptorRegions[DescriptorIndex].Type) ||
            (MemoryBootloader == MemoryDescriptorRegions[DescriptorIndex].Type) ||
            (MemoryACPI == MemoryDescriptorRegions[DescriptorIndex].Type))
        {
            Status = SystemPagingMapPages
            (
                BootstrapInformation->PageMapLevel4PhysicalAddress,
                BootstrapInformation->DirectMapBaseAddress + MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PageCount,
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED,
                MemoryCacheWriteBack,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapFreePages,
                &SystemMemoryBootstrapPhysicalToVirtual
            );

            if (E_OK != Status)
            {
                goto Cleanup;
            }
        }

        else if (MemoryFramebuffer == MemoryDescriptorRegions[DescriptorIndex].Type)
        {
            Status = SystemPagingMapPages
            (
                BootstrapInformation->PageMapLevel4PhysicalAddress,
                BootstrapInformation->DirectMapBaseAddress + MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PageCount,
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED,
                MemoryCacheWriteCombining,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapFreePages,
                &SystemMemoryBootstrapPhysicalToVirtual
            );

            if (E_OK != Status)
            {
                goto Cleanup;
            }
        }

        else if (MemoryKernelImage == MemoryDescriptorRegions[DescriptorIndex].Type)
        {
            Status = SystemPagingMapPages
            (
                BootstrapInformation->PageMapLevel4PhysicalAddress,
                BootstrapInformation->KernelBaseAddress,
                MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PageCount,
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED | SYSTEM_PAGING_MEMORY_FLAG_EXEC,
                MemoryCacheWriteBack,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapFreePages,
                &SystemMemoryBootstrapPhysicalToVirtual
            );

            if (E_OK != Status)
            {
                goto Cleanup;
            }

            /* Temporary memory map */
            Status = SystemPagingMapPages
            (
                BootstrapInformation->PageMapLevel4PhysicalAddress,
                MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PhysicalStart,
                MemoryDescriptor->PageCount,
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_EXEC,
                MemoryCacheWriteBack,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapFreePages,
                &SystemMemoryBootstrapPhysicalToVirtual
            );

            if (E_OK != Status)
            {
                goto Cleanup;
            }

            KernelPhysicalAddress = MemoryDescriptor->PhysicalStart;
        }
    }

    if (0 == KernelPhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapAllocatorClose(&BootstrapInformation->BootstapAllocatorReservedRegionStartAddress, &BootstrapInformation->BootstapAllocatorReservedNumberOfPages);
    if (E_OK != Status)
    {
        goto Cleanup;
    }
    LOG_INFO(u"Kernel Base Address: %x", KernelPhysicalAddress);
    SystemMemoryBootstrapJumpToHigherHalf(BootstrapInformation, KernelPhysicalAddress);
    
Cleanup:
    LOG_INFO(u"Total failure, abort!");
    if (E_OK != Status)
    {
        ASM(
            "cli\n\t"
            "1:\n\t"
            "hlt\n\t"
            "jmp 1b\n\t"
        );
    }

    return Status;
}

static VOID API SetPageAttributeTable(VOID)
{
    MsrWrite(PAGE_ATTRIBUTE_DECODING_TABLE_MSR, 0x0501040600070406ULL);
}

static VOID API SetNoExecuteFlag(VOID)
{
    UINT64 ExtendedFeatureEnableRegister = 0;
    MsrRead(EXTENDED_FEATURE_ENABLE_REGISTER_MSR, &ExtendedFeatureEnableRegister);
    MsrWrite(EXTENDED_FEATURE_ENABLE_REGISTER_MSR, ExtendedFeatureEnableRegister | MSR_ENABLE_NO_EXECUTE_FLAG);
}

static STATUS API SystemMemoryBootstrapFreePages(IN OUT UINT64 *PhysicalAddress)
{
    (VOID) PhysicalAddress;
    return E_OK;
}

static VIRTUAL_ADDRESS API SystemMemoryBootstrapPhysicalToVirtual(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    return (VIRTUAL_ADDRESS)PhysicalAddress;
}

static VOID API SystemMemoryBootstrapSetKernelBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    if (NULL_PTR != BootstrapInformation)
    {
        BootstrapInformation->KernelBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_KERNEL_BASE_ADDRESS;
    }
}

static VOID API SystemMemoryBootstrapSetDirectMappingBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    if (NULL_PTR != BootstrapInformation)
    {
        BootstrapInformation->DirectMapBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_DIRECT_MAP_BASE_ADDRESS;
    }
}

static VOID API SystemMemoryBootstrapSetStackBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    if (NULL_PTR != BootstrapInformation)
    {
        BootstrapInformation->StackBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_BASE;
    }
}

static STATUS API SystemMemoryBootstrapMemorySurvey(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation, OUT UINT64 *NumberOfNeededPages)
{
    STATUS Status = E_OK;
    UINT64 NumberOfPages = 0;
    UINT64 NumberOfRanges = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryRegionDescriptors = NULL_PTR;
    
    if ((NULL_PTR == BootstrapInformation) || (NULL_PTR == NumberOfNeededPages))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegionCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    MemoryRegionDescriptors = (MEMORY_REGION_DESCRIPTOR *) BootstrapInformation->MemoryDescriptorRegions;

    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; MemoryDescriptorIndex ++)
    {
        if ((MemoryUsable == MemoryRegionDescriptors[MemoryDescriptorIndex].Type) || 
            (MemoryBootloader == MemoryRegionDescriptors[MemoryDescriptorIndex].Type) ||
            (MemoryACPI == MemoryRegionDescriptors[MemoryDescriptorIndex].Type) ||
            (MemoryFramebuffer == MemoryRegionDescriptors[MemoryDescriptorIndex].Type))
        {
            NumberOfPages += MemoryRegionDescriptors[MemoryDescriptorIndex].PageCount;
        }

        if (MemoryKernelImage == MemoryRegionDescriptors[MemoryDescriptorIndex].Type)
        {
            NumberOfPages += (MemoryRegionDescriptors[MemoryDescriptorIndex].PageCount * 2);
        }
    }

    NumberOfRanges = BootstrapInformation->MemoryDescriptorRegionCount + 2;
    *NumberOfNeededPages = (NumberOfPages / 511) + (6 * NumberOfRanges) + (SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_SIZE / PHYSICAL_MEMORY_PAGE_SIZE) + 1;
    
Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NumberOfNeededPages)
        {
            *NumberOfNeededPages = 0;
        }
    }
    return Status;
}

VOID NORETURN SystemMemoryBootstrapJumpToHigherHalf
(
    SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation,
    UINT64 KernelPhysicalAddress
)
{
    UINT64 CalculatedNewEntry = 0;
    UINT64 PageMapLevel4PhysicalAddress = 0;
    UINT64 KernelStackTop = 0;
    CalculatedNewEntry =  BootstrapInformation->KernelBaseAddress + ((UINT64)HigherHafKernelEntry - KernelPhysicalAddress);
    PageMapLevel4PhysicalAddress = BootstrapInformation->PageMapLevel4PhysicalAddress;
    KernelStackTop = BootstrapInformation->StackBaseAddress + SYSTEM_MEMORY_BOOTSTRAP_KERNEL_STACK_SIZE;
    ASM(
        "cli\n\t"

        /* move inputs into known registers FIRST */
        "mov %0, %%rcx\n\t"
        "mov %1, %%rax\n\t"
        "mov %2, %%rbx\n\t"

        /* now do the switch */
        "mov %%rcx, %%cr3\n\t"
        "mov %%rax, %%rsp\n\t"

        /* ABI alignment fix for jmp */
        "sub $40, %%rsp\n\t"

        /* jump absolute */
        "jmp *%%rbx\n\t"
        :
        : "r"(PageMapLevel4PhysicalAddress),
          "r"(KernelStackTop),
          "r"(CalculatedNewEntry)
        : "rax", "rbx", "rcx", "memory"
    );
    __builtin_unreachable();
}
