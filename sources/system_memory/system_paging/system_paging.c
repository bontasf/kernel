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

#include "system_paging.h"
#include "utils.h"
#include "msr.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_PAGING"

/* Page table entry bits */
#define SYSTEM_PAGING_ENTRY_PRESENT_MASK                (1ULL << 0ULL)
#define SYSTEM_PAGING_ENTRY_READ_WRITE_MASK             (1ULL << 1ULL)
#define SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK        (1ULL << 2ULL)
#define SYSTEM_PAGING_ENTRY_WRITE_THROUGH_MASK          (1ULL << 3ULL)
#define SYSTEM_PAGING_ENTRY_CACHE_DISABLE_MASK          (1ULL << 4ULL)
#define SYSTEM_PAGING_ENTRY_PAGE_SIZE_MASK              (1ULL << 7ULL)
#define SYSTEM_PAGING_ENTRY_PAGE_ATTRIBUTE_TABLE_MASK   (1ULL << 7ULL)
#define SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK        (1ULL << 63ULL)
#define SYSTEM_PAGING_ENTRY_ADDRESS_MASK                (0x000FFFFFFFFFF000ULL)

/* Processor state the page tables rely on */
#define SYSTEM_PAGING_CONTROL_REGISTER_0_WRITE_PROTECT          (1ULL << 16ULL)
#define SYSTEM_PAGING_CONTROL_REGISTER_4_PAGE_GLOBAL_ENABLE     (1ULL << 7ULL)
#define SYSTEM_PAGING_CPUID_FEATURES_LEAF                       (0x00000001U)
#define SYSTEM_PAGING_CPUID_FEATURES_EDX_PAGE_ATTRIBUTE_TABLE   (1U << 16U)
#define SYSTEM_PAGING_CPUID_EXTENDED_MAXIMUM_LEAF               (0x80000000U)
#define SYSTEM_PAGING_CPUID_EXTENDED_FEATURES_LEAF              (0x80000001U)
#define SYSTEM_PAGING_CPUID_EXTENDED_FEATURES_EDX_NO_EXECUTE    (1U << 20U)

/* Root entries */
#define SYSTEM_PAGING_ROOT_ENTRY_COUNT                  (512ULL)
#define SYSTEM_PAGING_KERNEL_HALF_FIRST_ROOT_ENTRY      (256ULL)

/* Highest physical address a page table entry can hold, plus one */
#define SYSTEM_PAGING_PHYSICAL_ADDRESS_LIMIT            (1ULL << 52ULL)

#define SYSTEM_PAGING_MEMORY_FLAGS_ALL                  (SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_EXECUTE | \
                                                         SYSTEM_PAGING_MEMORY_FLAG_USER_MODE)
#define SYSTEM_PAGING_MEMORY_FLAGS_UPDATABLE            (SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE | SYSTEM_PAGING_MEMORY_FLAG_EXECUTE)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef enum _SYSTEM_PAGING_PAGE_LEVEL
{
    SystemPagingPageLevelPageMapLevel4,
    SystemPagingPageLevelPageDirectoryPointerTable,
    SystemPagingPageLevelPageDirectory,
    SystemPagingPageLevelPageTable,
    SystemPagingPageLevelInvalid
} SYSTEM_PAGING_PAGE_LEVEL;

typedef struct _SYSTEM_PAGING_WALK_RESULT
{
    UINT64 *Entry;
    SYSTEM_PAGING_PAGE_LEVEL PageLevel;
    BOOLEAN IsUserReachable;
    BOOLEAN IsExecutable;
} SYSTEM_PAGING_WALK_RESULT;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemPagingCheckRange
(
    IN CONST CHAR16 *FunctionName,
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

static STATUS API SystemPagingCheckCacheType(IN CONST CHAR16 *FunctionName, IN MEMORY_CACHE_TYPE MemoryCacheType);

static STATUS API SystemPagingCheckUnloadedRoot
(
    IN CONST CHAR16 *FunctionName,
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

static STATUS API SystemPagingInvalidatePage(IN VIRTUAL_ADDRESS VirtualAddress);

static STATUS API SystemPagingNextTable
(
    IN OUT UINT64 *Entry,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsLowerHalf,
    OUT UINT64 **Table,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    OUT SYSTEM_PAGING_WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

static STATUS API SystemPagingDestroyTable
(
    IN PHYSICAL_ADDRESS TablePhysicalAddress,
    IN SYSTEM_PAGING_PAGE_LEVEL PageLevel,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPagingInitProcessor(VOID)
{
    STATUS Status = E_OK;
    UINT32 Eax = 0;
    UINT32 Ebx = 0;
    UINT32 Ecx = 0;
    UINT32 Edx = 0;
    UINT64 ExtendedFeatureEnableRegister = 0;
    UINT64 ControlRegister = 0;

    ASM("cpuid" : "=a"(Eax), "=b"(Ebx), "=c"(Ecx), "=d"(Edx) : "a"(SYSTEM_PAGING_CPUID_FEATURES_LEAF), "c"(0U));
    if (0 == (Edx & SYSTEM_PAGING_CPUID_FEATURES_EDX_PAGE_ATTRIBUTE_TABLE))
    {
        LOG_ERROR(u"InitProcessor: the processor has no page attribute table, CPUID EDX %x", (UINT64)Edx);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    ASM("cpuid" : "=a"(Eax), "=b"(Ebx), "=c"(Ecx), "=d"(Edx) : "a"(SYSTEM_PAGING_CPUID_EXTENDED_MAXIMUM_LEAF), "c"(0U));
    if (Eax < SYSTEM_PAGING_CPUID_EXTENDED_FEATURES_LEAF)
    {
        LOG_ERROR(u"InitProcessor: CPUID has no extended features leaf, highest extended leaf %x", (UINT64)Eax);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    ASM("cpuid" : "=a"(Eax), "=b"(Ebx), "=c"(Ecx), "=d"(Edx) : "a"(SYSTEM_PAGING_CPUID_EXTENDED_FEATURES_LEAF), "c"(0U));
    if (0 == (Edx & SYSTEM_PAGING_CPUID_EXTENDED_FEATURES_EDX_NO_EXECUTE))
    {
        LOG_ERROR(u"InitProcessor: the processor has no no-execute bit, CPUID EDX %x", (UINT64)Edx);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = MsrWrite(MSR_PAGE_ATTRIBUTE_TABLE, SYSTEM_MEMORY_PAGE_ATTRIBUTE_TABLE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"InitProcessor: writing the PAT MSR failed with status %x", Status);
        goto Cleanup;
    }

    Status = MsrRead(MSR_EXTENDED_FEATURE_ENABLE_REGISTER, &ExtendedFeatureEnableRegister);
    if (E_OK != Status)
    {
        LOG_ERROR(u"InitProcessor: reading EFER failed with status %x", Status);
        goto Cleanup;
    }

    Status = MsrWrite(MSR_EXTENDED_FEATURE_ENABLE_REGISTER, ExtendedFeatureEnableRegister | MSR_EXTENDED_FEATURE_ENABLE_NO_EXECUTE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"InitProcessor: writing EFER failed with status %x", Status);
        goto Cleanup;
    }

    ASM("mov %%cr0, %0" : "=r"(ControlRegister));
    ControlRegister |= SYSTEM_PAGING_CONTROL_REGISTER_0_WRITE_PROTECT;
    ASM("mov %0, %%cr0" : : "r"(ControlRegister) : "memory");

    ASM("mov %%cr4, %0" : "=r"(ControlRegister));
    ControlRegister &= ~SYSTEM_PAGING_CONTROL_REGISTER_4_PAGE_GLOBAL_ENABLE;
    ASM("mov %0, %%cr4" : : "r"(ControlRegister) : "memory");

Cleanup:
    return Status;
}

STATUS API SystemPagingMapPages
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN MEMORY_CACHE_TYPE MemoryCacheType,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    SYSTEM_PAGING_WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = SystemPagingPageLevelInvalid
    };
    PHYSICAL_ADDRESS CurrentPhysicalAddress = 0;
    VIRTUAL_ADDRESS CurrentVirtualAddress = 0;
    UINT64 FailedMapIndex = 0;
    UINT64 PageTableEntry = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"MapPages: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"MapPages: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != (VirtualAddress % SYSTEM_MEMORY_PAGE_SIZE)) || (0 == PageCount))
    {
        LOG_ERROR(u"MapPages: virtual address %x is not page aligned or page count %u is 0", VirtualAddress, PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckRange(u"MapPages", PageMapLevel4PhysicalAddress, VirtualAddress, PageCount, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        LOG_ERROR(u"MapPages: physical address %x is not page aligned", PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((PhysicalAddress >= SYSTEM_PAGING_PHYSICAL_ADDRESS_LIMIT) ||
        (PageCount > ((SYSTEM_PAGING_PHYSICAL_ADDRESS_LIMIT - PhysicalAddress) / SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"MapPages: physical range %x + %u pages passes the physical address limit", PhysicalAddress, PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (Flags & ~SYSTEM_PAGING_MEMORY_FLAGS_ALL))
    {
        LOG_ERROR(u"MapPages: unknown flags %x", Flags & ~SYSTEM_PAGING_MEMORY_FLAGS_ALL);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckCacheType(u"MapPages", MemoryCacheType);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == AllocatePages)
    {
        LOG_ERROR(u"MapPages: allocate pages callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE)) && (VirtualAddress >= SYSTEM_MEMORY_HIGHER_HALF_START))
    {
        LOG_ERROR(u"MapPages: %x is in the kernel half and cannot be mapped for user mode", VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentPhysicalAddress = PhysicalAddress;
    CurrentVirtualAddress = VirtualAddress;
    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex ++)
    {
        Status = SystemPagingWalkVirtualMemorySpace
        (
            PageMapLevel4PhysicalAddress,
            CurrentVirtualAddress,
            TRUE,
            &WalkResult,
            AllocatePages,
            PhysicalToVirtual
        );
        if (E_OK != Status)
        {
            LOG_ERROR(u"MapPages: walk for %x failed with status %x", CurrentVirtualAddress, Status);
            FailedMapIndex = PageIndex;
            goto Cleanup;
        }

        if (SystemPagingPageLevelPageTable != WalkResult.PageLevel)
        {
            LOG_ERROR(u"MapPages: %x is not in a 4 KiB page table", CurrentVirtualAddress);
            FailedMapIndex = PageIndex;
            Status = E_NOT_SUPPORTED;
            goto Cleanup;
        }

        if (0 != (*WalkResult.Entry & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
        {
            LOG_ERROR(u"MapPages: %x is already mapped", CurrentVirtualAddress);
            FailedMapIndex = PageIndex;
            Status = E_INVALID_PARAMETER;
            goto Cleanup;
        }

        if ((0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE)) && (FALSE == WalkResult.IsUserReachable))
        {
            LOG_ERROR(u"MapPages: a table above %x is not reachable from user mode", CurrentVirtualAddress);
            FailedMapIndex = PageIndex;
            Status = E_INVALID_PARAMETER;
            goto Cleanup;
        }

        if ((0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE)) && (FALSE == WalkResult.IsExecutable))
        {
            LOG_ERROR(u"MapPages: a table above %x forbids execution", CurrentVirtualAddress);
            FailedMapIndex = PageIndex;
            Status = E_INVALID_PARAMETER;
            goto Cleanup;
        }

        PageTableEntry = CurrentPhysicalAddress & SYSTEM_PAGING_ENTRY_ADDRESS_MASK;
        PageTableEntry |= SYSTEM_PAGING_ENTRY_PRESENT_MASK;
        if (0 != ((UINT64)MemoryCacheType & (1ULL << 0ULL)))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_WRITE_THROUGH_MASK;
        }
        if (0 != ((UINT64)MemoryCacheType & (1ULL << 1ULL)))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_CACHE_DISABLE_MASK;
        }
        if (0 != ((UINT64)MemoryCacheType & (1ULL << 2ULL)))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_PAGE_ATTRIBUTE_TABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_READ_WRITE_MASK;
        }
        if (0 == (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
        }

        *WalkResult.Entry = PageTableEntry;
        CurrentPhysicalAddress += SYSTEM_MEMORY_PAGE_SIZE;
        CurrentVirtualAddress += SYSTEM_MEMORY_PAGE_SIZE;
    }

Cleanup:
    if ((E_OK != Status) && (0 != FailedMapIndex))
    {
        if (E_OK != SystemPagingUnmapPages(PageMapLevel4PhysicalAddress, VirtualAddress, FailedMapIndex, PhysicalToVirtual))
        {
            LOG_ERROR(u"MapPages: rolling back %u pages at %x failed, they stay mapped", FailedMapIndex, VirtualAddress);
        }
    }

    return Status;
}

STATUS API SystemPagingUnmapPages
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    SYSTEM_PAGING_WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = SystemPagingPageLevelInvalid
    };
    VIRTUAL_ADDRESS CurrentVirtualAddress = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"UnmapPages: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"UnmapPages: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != (VirtualAddress % SYSTEM_MEMORY_PAGE_SIZE)) || (0 == PageCount))
    {
        LOG_ERROR(u"UnmapPages: virtual address %x is not page aligned or page count %u is 0", VirtualAddress, PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckRange(u"UnmapPages", PageMapLevel4PhysicalAddress, VirtualAddress, PageCount, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    /* First pass: every page must be mapped before anything changes */
    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex++)
    {
        CurrentVirtualAddress = VirtualAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        Status = SystemPagingWalkVirtualMemorySpace(PageMapLevel4PhysicalAddress, CurrentVirtualAddress, FALSE, &WalkResult, NULL_PTR, PhysicalToVirtual);
        if ((E_OK == Status) && (SystemPagingPageLevelPageTable != WalkResult.PageLevel))
        {
            Status = E_NOT_SUPPORTED;
        }

        if ((E_OK == Status) && (0 == (*WalkResult.Entry & SYSTEM_PAGING_ENTRY_PRESENT_MASK)))
        {
            Status = E_NOT_FOUND;
        }

        if (E_OK != Status)
        {
            LOG_ERROR(u"UnmapPages: %x is not a mapped 4 KiB page, status %x", CurrentVirtualAddress, Status);
            goto Cleanup;
        }
    }

    /* Second pass: clear each entry and drop its translation; frames and tables stay */
    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex++)
    {
        CurrentVirtualAddress = VirtualAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        Status = SystemPagingWalkVirtualMemorySpace(PageMapLevel4PhysicalAddress, CurrentVirtualAddress, FALSE, &WalkResult, NULL_PTR, PhysicalToVirtual);
        if (E_OK != Status)
        {
            LOG_ERROR(u"UnmapPages: %x vanished between the two passes, status %x", CurrentVirtualAddress, Status);
            goto Cleanup;
        }

        *WalkResult.Entry = 0;

        Status = SystemPagingInvalidatePage(CurrentVirtualAddress);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

STATUS API SystemPagingQuery
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    SYSTEM_PAGING_WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = SystemPagingPageLevelInvalid
    };
    UINT64 WalkEntry = 0;
    UINT64 FlagsResult = 0;
    UINT64 MemoryCacheTypeResult = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"Query: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((VirtualAddress >= SYSTEM_MEMORY_LOWER_HALF_END) && (VirtualAddress < SYSTEM_MEMORY_HIGHER_HALF_START))
    {
        LOG_ERROR(u"Query: virtual address %x is not canonical", VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"Query: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingWalkVirtualMemorySpace
    (
        PageMapLevel4PhysicalAddress,
        VirtualAddress,
        FALSE,
        &WalkResult,
        NULL_PTR,
        PhysicalToVirtual
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemPagingPageLevelPageTable != WalkResult.PageLevel)
    {
        LOG_ERROR(u"Query: %x is not in a 4 KiB page table", VirtualAddress);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    WalkEntry = *WalkResult.Entry;
    if (0 == (WalkEntry & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (NULL_PTR != PhysicalAddress)
    {
        *PhysicalAddress = WalkEntry & SYSTEM_PAGING_ENTRY_ADDRESS_MASK;
    }

    if (NULL_PTR != Flags)
    {
        if (0 != (WalkEntry & SYSTEM_PAGING_ENTRY_READ_WRITE_MASK))
        {
            FlagsResult |= SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE;
        }

        if ((0 != (WalkEntry & SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK)) && (TRUE == WalkResult.IsUserReachable))
        {
            FlagsResult |= SYSTEM_PAGING_MEMORY_FLAG_USER_MODE;
        }

        if ((0 == (WalkEntry & SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK)) && (TRUE == WalkResult.IsExecutable))
        {
            FlagsResult |= SYSTEM_PAGING_MEMORY_FLAG_EXECUTE;
        }

        *Flags = FlagsResult;
    }

    if (NULL_PTR != MemoryCacheType)
    {
        if (0 != (WalkEntry & SYSTEM_PAGING_ENTRY_WRITE_THROUGH_MASK))
        {
            MemoryCacheTypeResult |= 1ULL << 0ULL;
        }

        if (0 != (WalkEntry & SYSTEM_PAGING_ENTRY_CACHE_DISABLE_MASK))
        {
            MemoryCacheTypeResult |= 1ULL << 1ULL;
        }

        if (0 != (WalkEntry & SYSTEM_PAGING_ENTRY_PAGE_ATTRIBUTE_TABLE_MASK))
        {
            MemoryCacheTypeResult |= 1ULL << 2ULL;
        }

        *MemoryCacheType = (MEMORY_CACHE_TYPE)MemoryCacheTypeResult;
    }

Cleanup:
    return Status;
}

STATUS API SystemPagingUpdateFlags
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    SYSTEM_PAGING_WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = SystemPagingPageLevelInvalid
    };
    VIRTUAL_ADDRESS CurrentVirtualAddress = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"UpdateFlags: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"UpdateFlags: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != (VirtualAddress % SYSTEM_MEMORY_PAGE_SIZE)) || (0 == PageCount))
    {
        LOG_ERROR(u"UpdateFlags: virtual address %x is not page aligned or page count %u is 0", VirtualAddress, PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckRange(u"UpdateFlags", PageMapLevel4PhysicalAddress, VirtualAddress, PageCount, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != (Flags & ~SYSTEM_PAGING_MEMORY_FLAGS_UPDATABLE))
    {
        LOG_ERROR(u"UpdateFlags: flags %x cannot be changed, only read-write and execute can", Flags & ~SYSTEM_PAGING_MEMORY_FLAGS_UPDATABLE);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    /* First pass: every page must be mapped before anything changes */
    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex++)
    {
        CurrentVirtualAddress = VirtualAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        Status = SystemPagingWalkVirtualMemorySpace(PageMapLevel4PhysicalAddress, CurrentVirtualAddress, FALSE, &WalkResult, NULL_PTR, PhysicalToVirtual);
        if ((E_OK == Status) && (SystemPagingPageLevelPageTable != WalkResult.PageLevel))
        {
            Status = E_NOT_SUPPORTED;
        }

        if ((E_OK == Status) && (0 == (*WalkResult.Entry & SYSTEM_PAGING_ENTRY_PRESENT_MASK)))
        {
            Status = E_NOT_FOUND;
        }

        if (E_OK != Status)
        {
            LOG_ERROR(u"UpdateFlags: %x is not a mapped 4 KiB page, status %x", CurrentVirtualAddress, Status);
            goto Cleanup;
        }

        if ((0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE)) && (FALSE == WalkResult.IsExecutable))
        {
            LOG_ERROR(u"UpdateFlags: a table above %x forbids execution", CurrentVirtualAddress);
            Status = E_INVALID_PARAMETER;
            goto Cleanup;
        }
    }

    /* Second pass: write each entry and drop its stale translation */
    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex++)
    {
        CurrentVirtualAddress = VirtualAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        Status = SystemPagingWalkVirtualMemorySpace(PageMapLevel4PhysicalAddress, CurrentVirtualAddress, FALSE, &WalkResult, NULL_PTR, PhysicalToVirtual);
        if (E_OK != Status)
        {
            LOG_ERROR(u"UpdateFlags: %x vanished between the two passes, status %x", CurrentVirtualAddress, Status);
            goto Cleanup;
        }

        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE))
        {
            *WalkResult.Entry |= SYSTEM_PAGING_ENTRY_READ_WRITE_MASK;
        }
        else
        {
            *WalkResult.Entry &= ~SYSTEM_PAGING_ENTRY_READ_WRITE_MASK;
        }

        if (0 == (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE))
        {
            *WalkResult.Entry |= SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK;
        }
        else
        {
            *WalkResult.Entry &= ~SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK;
        }

        Status = SystemPagingInvalidatePage(CurrentVirtualAddress);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

STATUS API SystemPagingFillKernelHalf
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;
    PHYSICAL_ADDRESS TablePhysicalAddress = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"FillKernelHalf: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"FillKernelHalf: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckUnloadedRoot(u"FillKernelHalf", PageMapLevel4PhysicalAddress, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == AllocatePages)
    {
        LOG_ERROR(u"FillKernelHalf: allocate pages callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageMapLevel4 = (UINT64 *)PhysicalToVirtual(PageMapLevel4PhysicalAddress);
    for (UINT64 PageMapLevel4Index = SYSTEM_PAGING_KERNEL_HALF_FIRST_ROOT_ENTRY; PageMapLevel4Index < SYSTEM_PAGING_ROOT_ENTRY_COUNT; PageMapLevel4Index ++)
    {
        if (0 == (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
        {
            TablePhysicalAddress = 0;
            Status = AllocatePages(&TablePhysicalAddress, 1);
            if (E_OK != Status)
            {
                LOG_ERROR(u"FillKernelHalf: no frame for the table of root entry %u, status %x", PageMapLevel4Index, Status);
                Status = E_OUT_OF_MEMORY;
                goto Cleanup;
            }

            MemorySet((VOID *)PhysicalToVirtual(TablePhysicalAddress), 0, SYSTEM_MEMORY_PAGE_SIZE);
            PageMapLevel4[PageMapLevel4Index] = TablePhysicalAddress | SYSTEM_PAGING_ENTRY_READ_WRITE_MASK | SYSTEM_PAGING_ENTRY_PRESENT_MASK;
        }
    }

Cleanup:
    return Status;
}

STATUS API SystemPagingSetRootEntriesNoExecute
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN UINT64 FirstRootEntry,
    IN UINT64 RootEntryCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"SetRootEntriesNoExecute: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"SetRootEntriesNoExecute: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingCheckUnloadedRoot(u"SetRootEntriesNoExecute", PageMapLevel4PhysicalAddress, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((FirstRootEntry < SYSTEM_PAGING_KERNEL_HALF_FIRST_ROOT_ENTRY) || (FirstRootEntry >= SYSTEM_PAGING_ROOT_ENTRY_COUNT))
    {
        LOG_ERROR(u"SetRootEntriesNoExecute: root entry %u is not in the kernel half", FirstRootEntry);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == RootEntryCount) || (RootEntryCount > (SYSTEM_PAGING_ROOT_ENTRY_COUNT - FirstRootEntry)))
    {
        LOG_ERROR(u"SetRootEntriesNoExecute: %u root entries from %u is 0 or passes the last entry", RootEntryCount, FirstRootEntry);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageMapLevel4 = (UINT64 *)PhysicalToVirtual(PageMapLevel4PhysicalAddress);

    /* First pass: every entry must have its table before anything changes */
    for (UINT64 PageMapLevel4Index = FirstRootEntry; PageMapLevel4Index < (FirstRootEntry + RootEntryCount); PageMapLevel4Index ++)
    {
        if (0 == (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
        {
            LOG_ERROR(u"SetRootEntriesNoExecute: root entry %u is not present", PageMapLevel4Index);
            Status = E_NOT_FOUND;
            goto Cleanup;
        }
    }

    for (UINT64 PageMapLevel4Index = FirstRootEntry; PageMapLevel4Index < (FirstRootEntry + RootEntryCount); PageMapLevel4Index ++)
    {
        PageMapLevel4[PageMapLevel4Index] |= SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK;
    }

Cleanup:
    return Status;
}

STATUS API SystemPagingDestroyLowerHalf
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    STATUS TableStatus = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;
    PHYSICAL_ADDRESS LoadedPageMapLevel4PhysicalAddress = 0;

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"DestroyLowerHalf: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == FreePages)
    {
        LOG_ERROR(u"DestroyLowerHalf: free pages callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"DestroyLowerHalf: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ASM("mov %%cr3, %0" : "=r"(LoadedPageMapLevel4PhysicalAddress));
    if (PageMapLevel4PhysicalAddress == (LoadedPageMapLevel4PhysicalAddress & SYSTEM_PAGING_ENTRY_ADDRESS_MASK))
    {
        LOG_ERROR(u"DestroyLowerHalf: root table %x is loaded on this core", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageMapLevel4 = (UINT64 *)PhysicalToVirtual(PageMapLevel4PhysicalAddress);
    for (UINT64 PageMapLevel4Index = 0; PageMapLevel4Index < 256; PageMapLevel4Index ++)
    {
        if (0 != (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
        {
            TableStatus = SystemPagingDestroyTable
            (
                PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK,
                SystemPagingPageLevelPageDirectoryPointerTable,
                FreePages,
                PhysicalToVirtual
            );
            if ((E_OK != TableStatus) && (E_OK == Status))
            {
                Status = TableStatus;
            }

            PageMapLevel4[PageMapLevel4Index] = 0;
        }
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPagingCheckRange
(
    IN CONST CHAR16 *FunctionName,
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    UINT64 PagesUntilEndOfHalf = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckRange: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"%s: root table %x is 0 or not page aligned", FunctionName, PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"%s: physical to virtual callback is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (VirtualAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        LOG_ERROR(u"%s: virtual address %x is not page aligned", FunctionName, VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"%s: page count is 0", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (VirtualAddress < SYSTEM_MEMORY_LOWER_HALF_END)
    {
        PagesUntilEndOfHalf = (SYSTEM_MEMORY_LOWER_HALF_END - VirtualAddress) / SYSTEM_MEMORY_PAGE_SIZE;
    }
    else if (VirtualAddress >= SYSTEM_MEMORY_HIGHER_HALF_START)
    {
        PagesUntilEndOfHalf = ((0xFFFFFFFFFFFFFFFFULL - VirtualAddress) / SYSTEM_MEMORY_PAGE_SIZE) + 1;
    }
    else
    {
        LOG_ERROR(u"%s: virtual address %x is not canonical", FunctionName, VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageCount > PagesUntilEndOfHalf)
    {
        LOG_ERROR(u"%s: %u pages from %x pass the end of its half", FunctionName, PageCount, VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPagingCheckCacheType(IN CONST CHAR16 *FunctionName, IN MEMORY_CACHE_TYPE MemoryCacheType)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckCacheType: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    switch (MemoryCacheType)
    {
        case MemoryCacheWriteBack:
        case MemoryCacheWriteThrough:
        case MemoryCacheUncacheableMinus:
        case MemoryCacheUncacheable:
        case MemoryCacheWriteCombining:
        case MemoryCacheWriteProtected:
            break;
        default:
            LOG_ERROR(u"%s: unknown memory cache type %u", FunctionName, (UINT64)MemoryCacheType);
            Status = E_INVALID_PARAMETER;
            break;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPagingCheckUnloadedRoot
(
    IN CONST CHAR16 *FunctionName,
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS LoadedPageMapLevel4PhysicalAddress = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckUnloadedRoot: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"%s: root table %x is 0 or not page aligned", FunctionName, PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"%s: physical to virtual callback is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ASM("mov %%cr3, %0" : "=r"(LoadedPageMapLevel4PhysicalAddress));
    if (PageMapLevel4PhysicalAddress == (LoadedPageMapLevel4PhysicalAddress & SYSTEM_PAGING_ENTRY_ADDRESS_MASK))
    {
        LOG_ERROR(u"%s: root table %x is loaded on this core", FunctionName, PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPagingInvalidatePage(IN VIRTUAL_ADDRESS VirtualAddress)
{
    STATUS Status = E_OK;

    if ((VirtualAddress >= SYSTEM_MEMORY_LOWER_HALF_END) && (VirtualAddress < SYSTEM_MEMORY_HIGHER_HALF_START))
    {
        LOG_ERROR(u"InvalidatePage: virtual address %x is not canonical", VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ASM("invlpg (%0)" : : "r"(VirtualAddress) : "memory");

Cleanup:
    return Status;
}

static STATUS API SystemPagingNextTable
(
    IN OUT UINT64 *Entry,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsLowerHalf,
    OUT UINT64 **Table,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS TablePhysicalAddress = 0;
    UINT64 NewEntry = 0;

    if (NULL_PTR == Entry)
    {
        LOG_ERROR(u"NextTable: entry is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Table)
    {
        LOG_ERROR(u"NextTable: table output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"NextTable: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((TRUE == CreateIfMissing) && (NULL_PTR == AllocatePages))
    {
        LOG_ERROR(u"NextTable: asked to create a table without an allocate pages callback");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Table = NULL_PTR;

    if (0 == (*Entry & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        if (FALSE == CreateIfMissing)
        {
            Status = E_NOT_FOUND;
            goto Cleanup;
        }

        Status = AllocatePages(&TablePhysicalAddress, 1);
        if (E_OK != Status)
        {
            LOG_ERROR(u"NextTable: no frame for a new table, status %x", Status);
            Status = E_OUT_OF_MEMORY;
            goto Cleanup;
        }

        MemorySet((VOID *)PhysicalToVirtual(TablePhysicalAddress), 0, SYSTEM_MEMORY_PAGE_SIZE);
        NewEntry = TablePhysicalAddress | SYSTEM_PAGING_ENTRY_READ_WRITE_MASK | SYSTEM_PAGING_ENTRY_PRESENT_MASK;
        if (TRUE == IsLowerHalf)
        {
            NewEntry |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
        }
        *Entry = NewEntry;
    }
    else if (0 != (*Entry & SYSTEM_PAGING_ENTRY_PAGE_SIZE_MASK))
    {
        LOG_ERROR(u"NextTable: entry %x maps a large page", *Entry);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *Table = (UINT64 *)PhysicalToVirtual(*Entry & SYSTEM_PAGING_ENTRY_ADDRESS_MASK);

Cleanup:
    return Status;
}

static STATUS API SystemPagingDestroyTable
(
    IN PHYSICAL_ADDRESS TablePhysicalAddress,
    IN SYSTEM_PAGING_PAGE_LEVEL PageLevel,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    STATUS EntryStatus = E_OK;
    UINT64 *Table = NULL_PTR;
    PHYSICAL_ADDRESS EntryPhysicalAddress = 0;
    PHYSICAL_ADDRESS TableToFree = TablePhysicalAddress;
    SYSTEM_PAGING_PAGE_LEVEL NextPageLevel = SystemPagingPageLevelInvalid;

    if ((0 == TablePhysicalAddress) || (0 != (TablePhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"DestroyTable: table %x is 0 or not page aligned", TablePhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SystemPagingPageLevelPageDirectoryPointerTable == PageLevel)
    {
        NextPageLevel = SystemPagingPageLevelPageDirectory;
    }
    else if (SystemPagingPageLevelPageDirectory == PageLevel)
    {
        NextPageLevel = SystemPagingPageLevelPageTable;
    }
    else if (SystemPagingPageLevelPageTable != PageLevel)
    {
        LOG_ERROR(u"DestroyTable: level %u is not a table below the root", (UINT64)PageLevel);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == FreePages)
    {
        LOG_ERROR(u"DestroyTable: free pages callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"DestroyTable: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Table = (UINT64 *)PhysicalToVirtual(TablePhysicalAddress);
    for (UINT64 EntryIndex = 0; EntryIndex < 512; EntryIndex ++)
    {
        if (0 != (Table[EntryIndex] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
        {
            EntryPhysicalAddress = Table[EntryIndex] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK;
            if (SystemPagingPageLevelPageTable == PageLevel)
            {
                EntryStatus = FreePages(&EntryPhysicalAddress);
                if (E_OK != EntryStatus)
                {
                    LOG_ERROR(u"DestroyTable: freeing frame %x failed with status %x", Table[EntryIndex] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK, EntryStatus);
                }
            }
            else if (0 != (Table[EntryIndex] & SYSTEM_PAGING_ENTRY_PAGE_SIZE_MASK))
            {
                LOG_ERROR(u"DestroyTable: entry %u of table %x maps a large page, left alone", EntryIndex, TablePhysicalAddress);
                EntryStatus = E_NOT_SUPPORTED;
            }
            else
            {
                EntryStatus = SystemPagingDestroyTable(EntryPhysicalAddress, NextPageLevel, FreePages, PhysicalToVirtual);
            }

            if ((E_OK != EntryStatus) && (E_OK == Status))
            {
                Status = EntryStatus;
            }

            Table[EntryIndex] = 0;
        }
    }

    EntryStatus = FreePages(&TableToFree);
    if (E_OK != EntryStatus)
    {
        LOG_ERROR(u"DestroyTable: freeing table %x failed with status %x", TablePhysicalAddress, EntryStatus);
        if (E_OK == Status)
        {
            Status = EntryStatus;
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    OUT SYSTEM_PAGING_WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    UINT16 PageMapLevel4Index = (VirtualAddress >> 39) & 0x1FF;
    UINT16 PageDirectoryPointerTableIndex = (VirtualAddress >> 30) & 0x1FF;
    UINT16 PageDirectoryIndex = (VirtualAddress >> 21) & 0x1FF;
    UINT16 PageTableIndex = (VirtualAddress >> 12) & 0x1FF;
    UINT64 *PageMapLevel4 = NULL_PTR;
    UINT64 *PageDirectoryPointerTable = NULL_PTR;
    UINT64 *PageDirectory = NULL_PTR;
    UINT64 *PageTable = NULL_PTR;
    BOOLEAN IsLowerHalf = (VirtualAddress < SYSTEM_MEMORY_LOWER_HALF_END);

    if (NULL_PTR == WalkResult)
    {
        LOG_ERROR(u"WalkVirtualMemorySpace: walk result output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageMapLevel4PhysicalAddress) || (0 != (PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"WalkVirtualMemorySpace: root table %x is 0 or not page aligned", PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((VirtualAddress >= SYSTEM_MEMORY_LOWER_HALF_END) && (VirtualAddress < SYSTEM_MEMORY_HIGHER_HALF_START))
    {
        LOG_ERROR(u"WalkVirtualMemorySpace: virtual address %x is not canonical", VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        LOG_ERROR(u"WalkVirtualMemorySpace: physical to virtual callback is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((TRUE == CreateIfMissing) && (NULL_PTR == AllocatePages))
    {
        LOG_ERROR(u"WalkVirtualMemorySpace: asked to create tables without an allocate pages callback");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageMapLevel4 = (UINT64 *)PhysicalToVirtual(PageMapLevel4PhysicalAddress);

    Status = SystemPagingNextTable(&PageMapLevel4[PageMapLevel4Index], CreateIfMissing, IsLowerHalf, &PageDirectoryPointerTable, AllocatePages, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPagingNextTable(&PageDirectoryPointerTable[PageDirectoryPointerTableIndex], CreateIfMissing, IsLowerHalf, &PageDirectory, AllocatePages, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPagingNextTable(&PageDirectory[PageDirectoryIndex], CreateIfMissing, IsLowerHalf, &PageTable, AllocatePages, PhysicalToVirtual);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    WalkResult->Entry = &PageTable[PageTableIndex];
    WalkResult->PageLevel = SystemPagingPageLevelPageTable;
    WalkResult->IsUserReachable = (0 != (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK)) &&
                                  (0 != (PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK)) &&
                                  (0 != (PageDirectory[PageDirectoryIndex] & SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK));
    WalkResult->IsExecutable = (0 == (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK)) &&
                               (0 == (PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK)) &&
                               (0 == (PageDirectory[PageDirectoryIndex] & SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK));

Cleanup:
    if ((E_OK != Status) && (NULL_PTR != WalkResult))
    {
        WalkResult->Entry = NULL_PTR;
        WalkResult->PageLevel = SystemPagingPageLevelInvalid;
        WalkResult->IsUserReachable = FALSE;
        WalkResult->IsExecutable = FALSE;
    }

    return Status;
}
