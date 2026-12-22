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

#include "system_paging.h"
#include "utils.h"

#define PAGE_TABLE_ADDRESS_MASK (0x000FFFFFFFFFF000ULL)
#define PRESENT_PAGE_MASK       (1ULL << 0ULL) 

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN UINT64 PageMapLevel4PhysicalAddress,
    IN UINT64 VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsUserModePage,
    OUT WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingMapPages
(
    IN UINT64 PageMapLevel4PhysicalAddress, 
    IN UINT64 VirtualAddress, 
    IN UINT64 PhysicalAddress, 
    IN UINT64 PageCount, 
    IN UINT64 Flags, 
    IN MEMORY_CACHE_TYPE MemoryCacheType,
    IN OPTIONAL SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = VirtualMemoryPageLevelInvalid
    };
    UINT64 CurrentPhysicalAddress = 0;
    UINT64 CurrentVirtualAddress = 0;
    UINT64 FailedMapIndex = 0;
    UINT64 PageTableEntry = 0;
    BOOLEAN IsUserModePage = FALSE;

    if (0 == PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (VirtualAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (Flags & SYSTEM_PAGING_MEMORY_USERMODE))
    {
        IsUserModePage = TRUE;
    }

    CurrentPhysicalAddress = PhysicalAddress;
    CurrentVirtualAddress = VirtualAddress;
    for (UINT64 PageIndex = 0; PageIndex < PageCount ; PageIndex ++)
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

        if (VirtualMemoryPageLevelPageTable != WalkResult.PageLevel)
        {
            /* Currently not supported */
            FailedMapIndex = PageIndex;
            Status = E_NOT_OK;
            goto Cleanup;
        }

        if (0 != ((*(WalkResult.Entry) & PRESENT_MASK)))
        {
            FailedMapIndex = PageIndex;
            Status = E_NOT_OK;
            goto Cleanup;
        }

        PageTableEntry = (CurrentPhysicalAddress & PAGE_TABLE_ADDRESS_MASK);
        PageTableEntry |= PRESENT_MASK;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 0ULL) & 1ULL) << 3ULL;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 1ULL) & 1ULL) << 4ULL;
        PageTableEntry |= (((UINT64)(MemoryCacheType) >> 2ULL) & 1ULL) << 7ULL;
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE))
        {
            PageTableEntry |= READ_WRITE_MASK;
        }
        if (0 == (Flags & SYSTEM_PAGING_MEMORY_FLAG_EXEC))
        {
            PageTableEntry |= EXECUTE_DISABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED))
        {
            PageTableEntry |= GLOBAL_ENABLE_MASK;
        }
        if (0 != (Flags & SYSTEM_PAGING_MEMORY_USERMODE))
        {
            PageTableEntry |= USER_SUPERVISOR_MASK;
        }

        *(WalkResult.Entry) = PageTableEntry;
        CurrentPhysicalAddress += PHYSICAL_MEMORY_PAGE_SIZE;
        CurrentVirtualAddress += PHYSICAL_MEMORY_PAGE_SIZE;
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
    IN UINT64 PageMapLevel4PhysicalAddress, 
    IN UINT64 VirtualAddress, 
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
    IN UINT64 PageMapLevel4PhysicalAddress, 
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    WALK_RESULT WalkResult =
    {
        .Entry = NULL_PTR,
        .PageLevel = VirtualMemoryPageLevelInvalid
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
    if (NULL_PTR != PhysicalAddress)
    {
        *PhysicalAddress = WalkEntry & PAGE_TABLE_ADDRESS_MASK;
    }

    /**
     * @todo add the rest.
     */
    
Cleanup:
    return Status;
}

static STATUS API SystemPagingWalkVirtualMemorySpace
(
    IN UINT64 PageMapLevel4PhysicalAddress,
    IN UINT64 VirtualAddress,
    IN BOOLEAN CreateIfMissing,
    IN BOOLEAN IsUserModePage,
    OUT WALK_RESULT *WalkResult,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
)
{
    STATUS Status = E_OK;
    UINT64 PageDirectoryPointerTablePhysicalAddress = 0;
    UINT64 PageDirectoryPhysicalAddress = 0;
    UINT64 PageTablePhysicalAddress = 0;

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
    if (0ULL == (PageMapLevel4[PageMapLevel4Index] & PRESENT_PAGE_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageDirectoryPointerTablePhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageDirectoryPointerTablePhysicalAddress), 0, PHYSICAL_MEMORY_PAGE_SIZE);
            PageDirectoryPointerTableResult = PageDirectoryPointerTablePhysicalAddress | READ_WRITE_MASK | PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageDirectoryPointerTableResult |= USER_SUPERVISOR_MASK;
            }
            PageMapLevel4[PageMapLevel4Index] = PageDirectoryPointerTableResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageDirectoryPointerTable = (UINT64 *)PhysicalToVirtual(PageMapLevel4[PageMapLevel4Index] & PAGE_TABLE_ADDRESS_MASK);
    if (0ULL == (PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & PRESENT_PAGE_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageDirectoryPhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageDirectoryPhysicalAddress), 0, PHYSICAL_MEMORY_PAGE_SIZE);
            PageDirectoryResult = PageDirectoryPhysicalAddress | READ_WRITE_MASK | PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageDirectoryResult |= USER_SUPERVISOR_MASK;
            }
            PageDirectoryPointerTable[PageDirectoryPointerTableIndex] = PageDirectoryResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageDirectory = (UINT64 *)PhysicalToVirtual(PageDirectoryPointerTable[PageDirectoryPointerTableIndex] & PAGE_TABLE_ADDRESS_MASK);
    if (0ULL == (PageDirectory[PageDirectoryIndex] & PRESENT_PAGE_MASK))
    {
        if (TRUE == CreateIfMissing)
        {
            Status = AllocatePages(&PageTablePhysicalAddress, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
            MemorySet((VOID *)PhysicalToVirtual(PageTablePhysicalAddress), 0, PHYSICAL_MEMORY_PAGE_SIZE);
            PageTableResult = PageTablePhysicalAddress | READ_WRITE_MASK | PRESENT_MASK;
            if (TRUE == IsUserModePage)
            {
                PageTableResult |= USER_SUPERVISOR_MASK;
            }
            PageDirectory[PageDirectoryIndex] = PageTableResult;
        }
        else
        {
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    PageTable = (UINT64 *)PhysicalToVirtual(PageDirectory[PageDirectoryIndex] & PAGE_TABLE_ADDRESS_MASK);

    WalkResult->Entry = &PageTable[PageTableIndex];
    WalkResult->PageLevel = VirtualMemoryPageLevelPageTable;
Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != WalkResult)
        {
            WalkResult->Entry = NULL_PTR;
            WalkResult->PageLevel = VirtualMemoryPageLevelInvalid;
        }
    }

    return Status;
}
