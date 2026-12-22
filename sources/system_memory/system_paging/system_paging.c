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

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

/* Page table entry bits */
#define SYSTEM_PAGING_ENTRY_PRESENT_MASK            (1ULL << 0ULL)
#define SYSTEM_PAGING_ENTRY_READ_WRITE_MASK         (1ULL << 1ULL)
#define SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK    (1ULL << 2ULL)
#define SYSTEM_PAGING_ENTRY_GLOBAL_ENABLE_MASK      (1ULL << 8ULL)
#define SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK    (1ULL << 63ULL)
#define SYSTEM_PAGING_ENTRY_ADDRESS_MASK            (0x000FFFFFFFFFF000ULL)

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
} SYSTEM_PAGING_WALK_RESULT;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsUserModePage,
    OUT SYSTEM_PAGING_WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPagingMapPages
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN MEMORY_CACHE_TYPE MemoryCacheType,
    IN OPTIONAL SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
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
    BOOLEAN IsUserModePage = FALSE;

    if (0 == PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (VirtualAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE))
    {
        IsUserModePage = TRUE;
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
            IsUserModePage,
            &WalkResult,
            AllocatePages,
            PhysicalToVirtual
        );
        if (E_OK != Status)
        {
            FailedMapIndex = PageIndex;
            goto Cleanup;
        }

        if (SystemPagingPageLevelPageTable != WalkResult.PageLevel)
        {
            /* Currently not supported */
            FailedMapIndex = PageIndex;
            Status = E_NOT_OK;
            goto Cleanup;
        }

        if (0 != ((*(WalkResult.Entry) & SYSTEM_PAGING_ENTRY_PRESENT_MASK)))
        {
            FailedMapIndex = PageIndex;
            Status = E_NOT_OK;
            goto Cleanup;
        }

        PageTableEntry = (CurrentPhysicalAddress & SYSTEM_PAGING_ENTRY_ADDRESS_MASK);
        PageTableEntry |= SYSTEM_PAGING_ENTRY_PRESENT_MASK;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 0ULL) & 1ULL) << 3ULL;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 1ULL) & 1ULL) << 4ULL;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 2ULL) & 1ULL) << 7ULL;
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_READ_WRITE_MASK;
        }
        if (0 == (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_EXECUTE_DISABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_GLOBAL_ENABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE))
        {
            PageTableEntry |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
        }

        *(WalkResult.Entry) = PageTableEntry;
        CurrentPhysicalAddress += SYSTEM_MEMORY_PAGE_SIZE;
        CurrentVirtualAddress += SYSTEM_MEMORY_PAGE_SIZE;
    }

Cleanup:
    if (E_OK != Status)
    {
        (VOID) SystemPagingUnmapPages(PageMapLevel4PhysicalAddress, VirtualAddress, FailedMapIndex, FreePages, PhysicalToVirtual);
    }

    return Status;
}

STATUS API SystemPagingUnmapPages
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    (VOID) PageMapLevel4PhysicalAddress;
    (VOID) VirtualAddress;
    (VOID) PageCount;
    (VOID) FreePages;
    (VOID) PhysicalToVirtual;

    return E_NOT_OK;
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

    if (0 == PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemPagingWalkVirtualMemorySpace
    (
        PageMapLevel4PhysicalAddress,
        VirtualAddress,
        FALSE,
        FALSE,
        &WalkResult,
        NULL_PTR,
        PhysicalToVirtual
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    WalkEntry = *WalkResult.Entry;
    if (0 == (WalkEntry & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR != PhysicalAddress)
    {
        *PhysicalAddress = WalkEntry & SYSTEM_PAGING_ENTRY_ADDRESS_MASK;
    }

    /**
     * @todo add the rest.
     */

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsUserModePage,
    OUT SYSTEM_PAGING_WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PageDirectoryPointerTablePhysicalAddress = 0;
    PHYSICAL_ADDRESS PageDirectoryPhysicalAddress = 0;
    PHYSICAL_ADDRESS PageTablePhysicalAddress = 0;

    UINT64 PageDirectoryPointerTableResult = 0;
    UINT64 PageDirectoryResult = 0;
    UINT64 PageTableResult = 0;

    UINT16 PageMapLevel4Index = (VirtualAddress >> 39) & 0x1FF;
    UINT16 PageDirectoryPointerTableIndex = (VirtualAddress >> 30) & 0x1FF;
    UINT16 PageDirectoryIndex = (VirtualAddress >> 21) & 0x1FF;
    UINT16 PageTableIndex = (VirtualAddress >> 12) & 0x1FF;

    UINT64 *PageMapLevel4 = NULL_PTR;
    UINT64 *PageDirectoryPointerTable = NULL_PTR;
    UINT64 *PageDirectory = NULL_PTR;
    UINT64 *PageTable = NULL_PTR;

    if (0ULL == PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == WalkResult)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalToVirtual)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if ((TRUE == CreateIfMissing) && (NULL_PTR == AllocatePages))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageMapLevel4 = (UINT64 *)PhysicalToVirtual(PageMapLevel4PhysicalAddress);
    if (0ULL == (PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageDirectoryPointerTablePhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageDirectoryPointerTablePhysicalAddress), 0, SYSTEM_MEMORY_PAGE_SIZE);
            PageDirectoryPointerTableResult = PageDirectoryPointerTablePhysicalAddress | SYSTEM_PAGING_ENTRY_READ_WRITE_MASK | SYSTEM_PAGING_ENTRY_PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageDirectoryPointerTableResult |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
            }
            PageMapLevel4[PageMapLevel4Index] = PageDirectoryPointerTableResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageDirectoryPointerTable = (UINT64 *)PhysicalToVirtual(PageMapLevel4[PageMapLevel4Index] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK);
    if (0ULL == (PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageDirectoryPhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageDirectoryPhysicalAddress), 0, SYSTEM_MEMORY_PAGE_SIZE);
            PageDirectoryResult = PageDirectoryPhysicalAddress | SYSTEM_PAGING_ENTRY_READ_WRITE_MASK | SYSTEM_PAGING_ENTRY_PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageDirectoryResult |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
            }
            PageDirectoryPointerTable[PageDirectoryPointerTableIndex] = PageDirectoryResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageDirectory = (UINT64 *)PhysicalToVirtual(PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK);
    if (0ULL == (PageDirectory[PageDirectoryIndex] & SYSTEM_PAGING_ENTRY_PRESENT_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageTablePhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageTablePhysicalAddress), 0, SYSTEM_MEMORY_PAGE_SIZE);
            PageTableResult = PageTablePhysicalAddress | SYSTEM_PAGING_ENTRY_READ_WRITE_MASK | SYSTEM_PAGING_ENTRY_PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageTableResult |= SYSTEM_PAGING_ENTRY_USER_SUPERVISOR_MASK;
            }
            PageDirectory[PageDirectoryIndex] = PageTableResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageTable = (UINT64 *)PhysicalToVirtual(PageDirectory[PageDirectoryIndex] & SYSTEM_PAGING_ENTRY_ADDRESS_MASK);

    WalkResult->Entry = &PageTable[PageTableIndex];
    WalkResult->PageLevel = SystemPagingPageLevelPageTable;
Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != WalkResult)
        {
            WalkResult->Entry = NULL_PTR;
            WalkResult->PageLevel = SystemPagingPageLevelInvalid;
        }
    }

    return Status;
}
