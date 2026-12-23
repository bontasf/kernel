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

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "system_memory_bootstrap_setup.h"
#include "system_memory_types.h"
#include "system_paging.h"
#include "msr.h"
#include "system_memory_bootstrap_allocator.h"
#include "system_memory_bootstrap_relocator.h"
#include "utils.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_MEMORY_BOOTSTRAP_SETUP"

#define SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_SIZE         (16 * 4096)

#define SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_BASE_ADDRESS       (0xFFFFFFFF80000000ULL)
#define SYSTEM_MEMORY_BOOTSTRAP_SETUP_DIRECT_MAP_BASE_ADDRESS   (0xFFFF800000000000ULL)

#define SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_TOP          (0xFFFFFFFFFFFFF000ULL)
#define SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_BASE         (SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_TOP - SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_SIZE)

/***************************************************************************************************
 *  EXTERNAL FUNCTIONS
 **************************************************************************************************/

extern STATUS API HigherHafKernelEntry(VOID);

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemMemoryBootstrapSetupSetPageAttributeTable(VOID);

static STATUS API SystemMemoryBootstrapSetupSetNoExecuteFlag(VOID);

static STATUS API SystemMemoryBootstrapSetupFreePages(IN OUT PHYSICAL_ADDRESS *PhysicalAddress);

static VIRTUAL_ADDRESS API SystemMemoryBootstrapSetupPhysicalToVirtual(IN PHYSICAL_ADDRESS PhysicalAddress);

static STATUS API SystemMemoryBootstrapSetupSetKernelBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static STATUS API SystemMemoryBootstrapSetupSetDirectMappingBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static STATUS API SystemMemoryBootstrapSetupSetStackBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

static STATUS API SystemMemoryBootstrapSetupMemorySurvey(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation, OUT UINT64 *NumberOfNeededPages);

static STATUS API SystemMemoryBootstrapSetupJumpToHigherHalf
(
    IN SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation,
    IN PHYSICAL_ADDRESS KernelPhysicalAddress
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemMemoryBootstrapSetupHigherHalfKernel(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;
    UINT64 NumberOfPagesNeeded = 0;
    PHYSICAL_ADDRESS KernelStackBasePhysicalAddress = 0;
    UINT64 NumberOfPages = SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_SIZE / SYSTEM_MEMORY_PAGE_SIZE;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptorRegions = NULL_PTR;
    PHYSICAL_ADDRESS KernelPhysicalAddress = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptor = NULL_PTR;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"HigherHalfKernel: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        LOG_ERROR(u"HigherHalfKernel: memory descriptor regions address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegionCount)
    {
        LOG_ERROR(u"HigherHalfKernel: memory descriptor region count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupSetPageAttributeTable();
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupSetNoExecuteFlag();
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupSetKernelBaseAddress(BootstrapInformation);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupSetDirectMappingBaseAddress(BootstrapInformation);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupSetStackBaseAddress(BootstrapInformation);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupMemorySurvey(BootstrapInformation, &NumberOfPagesNeeded);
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
        goto Cleanup;
    }
    MemorySet((VOID *)BootstrapInformation->PageMapLevel4PhysicalAddress, 0U, SYSTEM_MEMORY_PAGE_SIZE);

    Status = SystemMemoryBootstrapAllocatorTake(&KernelStackBasePhysicalAddress, NumberOfPages);
    if (E_OK != Status)
    {
        goto Cleanup;
    }
    MemorySet((VOID *)KernelStackBasePhysicalAddress, 0U, SYSTEM_MEMORY_PAGE_SIZE * NumberOfPages);

    Status = SystemPagingMapPages
    (
        BootstrapInformation->PageMapLevel4PhysicalAddress,
        BootstrapInformation->StackBaseAddress,
        KernelStackBasePhysicalAddress,
        NumberOfPages,
        SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED,
        MemoryCacheWriteBack,
        &SystemMemoryBootstrapAllocatorTake,
        &SystemMemoryBootstrapSetupFreePages,
        &SystemMemoryBootstrapSetupPhysicalToVirtual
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
                &SystemMemoryBootstrapSetupFreePages,
                &SystemMemoryBootstrapSetupPhysicalToVirtual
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
                &SystemMemoryBootstrapSetupFreePages,
                &SystemMemoryBootstrapSetupPhysicalToVirtual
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
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED | SYSTEM_PAGING_MEMORY_FLAG_EXECUTE,
                MemoryCacheWriteBack,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapSetupFreePages,
                &SystemMemoryBootstrapSetupPhysicalToVirtual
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
                SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_EXECUTE,
                MemoryCacheWriteBack,
                &SystemMemoryBootstrapAllocatorTake,
                &SystemMemoryBootstrapSetupFreePages,
                &SystemMemoryBootstrapSetupPhysicalToVirtual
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
        LOG_ERROR(u"HigherHalfKernel: no kernel image region in the memory map");
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapAllocatorClose(&BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress, &BootstrapInformation->BootstrapAllocatorReservedNumberOfPages);
    if (E_OK != Status)
    {
        goto Cleanup;
    }
    LOG_INFO(u"Kernel Base Address: %x", KernelPhysicalAddress);

    Status = SystemMemoryBootstrapRelocatorApply(BootstrapInformation->KernelBaseAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemMemoryBootstrapSetupJumpToHigherHalf(BootstrapInformation, KernelPhysicalAddress);

Cleanup:
    if (E_OK != Status)
    {
        LOG_ERROR(u"HigherHalfKernel: failed with status %x, halting", Status);
        ASM(
            "cli\n\t"
            "1:\n\t"
            "hlt\n\t"
            "jmp 1b\n\t"
        );
    }

    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemMemoryBootstrapSetupSetPageAttributeTable(VOID)
{
    STATUS Status = E_OK;

    Status = MsrWrite(MSR_PAGE_ATTRIBUTE_TABLE, SYSTEM_MEMORY_PAGE_ATTRIBUTE_TABLE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SetPageAttributeTable: writing the PAT MSR failed with status %x", Status);
    }

    return Status;
}

static STATUS API SystemMemoryBootstrapSetupSetNoExecuteFlag(VOID)
{
    STATUS Status = E_OK;
    UINT64 ExtendedFeatureEnableRegister = 0;

    Status = MsrRead(MSR_EXTENDED_FEATURE_ENABLE_REGISTER, &ExtendedFeatureEnableRegister);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SetNoExecuteFlag: reading EFER failed with status %x", Status);
        goto Cleanup;
    }

    Status = MsrWrite(MSR_EXTENDED_FEATURE_ENABLE_REGISTER, ExtendedFeatureEnableRegister | MSR_EXTENDED_FEATURE_ENABLE_NO_EXECUTE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SetNoExecuteFlag: writing EFER failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemMemoryBootstrapSetupFreePages(IN OUT PHYSICAL_ADDRESS *PhysicalAddress)
{
    STATUS Status = E_OK;

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"FreePages: physical address pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    LOG_ERROR(u"FreePages: the bootstrap allocator cannot free %x", *PhysicalAddress);
    Status = E_NOT_SUPPORTED;

Cleanup:
    return Status;
}

static VIRTUAL_ADDRESS API SystemMemoryBootstrapSetupPhysicalToVirtual(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    return (VIRTUAL_ADDRESS)PhysicalAddress;
}

static STATUS API SystemMemoryBootstrapSetupSetKernelBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"SetKernelBaseAddress: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    BootstrapInformation->KernelBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_BASE_ADDRESS;

Cleanup:
    return Status;
}

static STATUS API SystemMemoryBootstrapSetupSetDirectMappingBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"SetDirectMappingBaseAddress: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    BootstrapInformation->DirectMapBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_SETUP_DIRECT_MAP_BASE_ADDRESS;

Cleanup:
    return Status;
}

static STATUS API SystemMemoryBootstrapSetupSetStackBaseAddress(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"SetStackBaseAddress: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    BootstrapInformation->StackBaseAddress = SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_BASE;

Cleanup:
    return Status;
}

static STATUS API SystemMemoryBootstrapSetupMemorySurvey(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation, OUT UINT64 *NumberOfNeededPages)
{
    STATUS Status = E_OK;
    UINT64 NumberOfPages = 0;
    UINT64 NumberOfRanges = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryRegionDescriptors = NULL_PTR;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"MemorySurvey: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == NumberOfNeededPages)
    {
        LOG_ERROR(u"MemorySurvey: number of needed pages output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        LOG_ERROR(u"MemorySurvey: memory descriptor regions address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegionCount)
    {
        LOG_ERROR(u"MemorySurvey: memory descriptor region count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemoryRegionDescriptors = (MEMORY_REGION_DESCRIPTOR *)BootstrapInformation->MemoryDescriptorRegions;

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
    *NumberOfNeededPages = (NumberOfPages / 511) + (6 * NumberOfRanges) + (SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_SIZE / SYSTEM_MEMORY_PAGE_SIZE) + 1;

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

static STATUS API SystemMemoryBootstrapSetupJumpToHigherHalf
(
    IN SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation,
    IN PHYSICAL_ADDRESS KernelPhysicalAddress
)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS CalculatedNewEntry = 0;
    PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress = 0;
    VIRTUAL_ADDRESS KernelStackTop = 0;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"JumpToHigherHalf: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == KernelPhysicalAddress) || (0 != (KernelPhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"JumpToHigherHalf: kernel physical address %x is 0 or not page aligned", KernelPhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == BootstrapInformation->PageMapLevel4PhysicalAddress) || (0 != (BootstrapInformation->PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"JumpToHigherHalf: root table %x is 0 or not page aligned", BootstrapInformation->PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((SYSTEM_MEMORY_HIGHER_HALF_START > BootstrapInformation->KernelBaseAddress) || (0 != (BootstrapInformation->KernelBaseAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"JumpToHigherHalf: kernel base address %x is not a page in the higher half", BootstrapInformation->KernelBaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((SYSTEM_MEMORY_HIGHER_HALF_START > BootstrapInformation->StackBaseAddress) || (0 != (BootstrapInformation->StackBaseAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"JumpToHigherHalf: stack base address %x is not a page in the higher half", BootstrapInformation->StackBaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((UINT64)HigherHafKernelEntry < KernelPhysicalAddress)
    {
        LOG_ERROR(u"JumpToHigherHalf: entry %x lies below the kernel image at %x", (UINT64)HigherHafKernelEntry, KernelPhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CalculatedNewEntry = BootstrapInformation->KernelBaseAddress + ((UINT64)HigherHafKernelEntry - KernelPhysicalAddress);
    PageMapLevel4PhysicalAddress = BootstrapInformation->PageMapLevel4PhysicalAddress;
    KernelStackTop = BootstrapInformation->StackBaseAddress + SYSTEM_MEMORY_BOOTSTRAP_SETUP_KERNEL_STACK_SIZE;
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

Cleanup:
    return Status;
}
