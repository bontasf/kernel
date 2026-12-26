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

#include "system_heap.h"

#include "system_memory_types.h"
#include "system_slab.h"
#include "system_log.h"
#include "system_virtual_range.h"
#include "system_virtual_memory.h"
#include "system_physical_memory.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_HEAP"

#define SYSTEM_HEAP_SIZE_CLASS_COUNT        (8ULL)
#define SYSTEM_HEAP_LARGEST_SMALL_SIZE      (2048ULL)

/* Large heap buffers live in root entry 321 of the address space */
#define SYSTEM_HEAP_REGION_BASE     (0xFFFFA08000000000ULL)
#define SYSTEM_HEAP_REGION_SIZE     (1ULL << 39)

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_ARENA *SystemHeapArena = NULL_PTR;

static SYSTEM_SLAB_CACHE *SystemHeapCaches[SYSTEM_HEAP_SIZE_CLASS_COUNT];

static CONST CHAR16 *CONST SystemHeapClassTags[SYSTEM_HEAP_SIZE_CLASS_COUNT] =
{
    u"H016", u"H032", u"H064", u"H128", u"H256", u"H512", u"H1KB", u"H2KB"
};

static CONST UINT32 SystemHeapClassSizes[SYSTEM_HEAP_SIZE_CLASS_COUNT] =
{
    16, 32, 64, 128, 256, 512, 1024, 2048
};

static SYSTEM_VIRTUAL_RANGE_REGION *SystemHeapRegion = NULL_PTR;

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemHeapKernelSpace = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemHeapAllocateSmall(OUT VOID **Buffer, IN UINT64 Size);

static STATUS API SystemHeapAllocateLarge(OUT VOID **Buffer, IN UINT64 Size);

static STATUS API SystemHeapFreeSmall(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Buffer);

static STATUS API SystemHeapFreeLarge(IN OUT VOID **Buffer);

static STATUS API SystemHeapReleasePages(IN VIRTUAL_ADDRESS Address, IN UINT64 PageCount);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemHeapInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;
    UINT64 CacheFailedIndex = 0;
    BOOLEAN IsUndoNeeded = FALSE;

    if (NULL_PTR != SystemHeapCaches[0])
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    IsUndoNeeded = TRUE;

    Status = SystemSlabGetKernelArena(&Arena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel arena failed with status %x", Status);
        goto Cleanup;
    }

    for (UINT64 CacheIndex = 0; CacheIndex < SYSTEM_HEAP_SIZE_CLASS_COUNT; CacheIndex ++)
    {
        Status = SystemSlabCacheCreate
        (
            &SystemHeapCaches[CacheIndex],
            Arena,
            SystemHeapClassTags[CacheIndex],
            SystemHeapClassSizes[CacheIndex]
        );
        if (E_OK != Status)
        {
            LOG_ERROR(u"Init: creating cache %s of %u bytes failed with status %x", SystemHeapClassTags[CacheIndex], (UINT64)SystemHeapClassSizes[CacheIndex], Status);
            CacheFailedIndex = CacheIndex;
            goto Cleanup;
        }
    }
    CacheFailedIndex = SYSTEM_HEAP_SIZE_CLASS_COUNT;

    Status = SystemVirtualMemoryGetKernelSpace(&SystemHeapKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate(&SystemHeapRegion, SYSTEM_HEAP_REGION_BASE, SYSTEM_HEAP_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the heap region failed with status %x", Status);
        goto Cleanup;
    }

    SystemHeapArena = Arena;

Cleanup:
    if ((E_OK != Status) && (TRUE == IsUndoNeeded))
    {
        for (UINT64 CacheIndex = 0; CacheIndex < CacheFailedIndex; CacheIndex ++)
        {
            (VOID) SystemSlabCacheDestroy(&SystemHeapCaches[CacheIndex]);
            SystemHeapCaches[CacheIndex] = NULL_PTR;
        }
        SystemHeapKernelSpace = NULL_PTR;
        SystemHeapRegion = NULL_PTR;
    }
    return Status;
}

STATUS API SystemHeapAllocate(OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;

    if (NULL_PTR == SystemHeapRegion)
    {
        LOG_ERROR(u"Allocate: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"Allocate: buffer output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Buffer)
    {
        LOG_ERROR(u"Allocate: buffer output is not NULL on entry: %x", (UINT64)*Buffer);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Size)
    {
        LOG_ERROR(u"Allocate: size is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Size <= SYSTEM_HEAP_LARGEST_SMALL_SIZE)
    {
        Status = SystemHeapAllocateSmall(Buffer, Size);
    }
    else
    {
        Status = SystemHeapAllocateLarge(Buffer, Size);
    }

Cleanup:
    return Status;
}

STATUS API SystemHeapFree(IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_CACHE *Cache = NULL_PTR;

    if (NULL_PTR == SystemHeapRegion)
    {
        LOG_ERROR(u"Free: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"Free: buffer pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Buffer)
    {
        LOG_ERROR(u"Free: buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindCache(SystemHeapArena, *Buffer, &Cache);
    if (E_NOT_FOUND == Status)
    {
        Status = SystemHeapFreeLarge(Buffer);
    }
    else if (E_OK == Status)
    {
        Status = SystemHeapFreeSmall(Cache, Buffer);
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemHeapAllocateSmall(OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;
    BOOLEAN FoundHeapCache = FALSE;
    UINT64 CacheClass = 0;

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"AllocateSmall: buffer output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == Size) || (Size > SYSTEM_HEAP_LARGEST_SMALL_SIZE))
    {
        LOG_ERROR(u"AllocateSmall: size %u is 0 or above %u", Size, SYSTEM_HEAP_LARGEST_SMALL_SIZE);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 CacheIndex = 0; (CacheIndex < SYSTEM_HEAP_SIZE_CLASS_COUNT) && (FALSE == FoundHeapCache); CacheIndex ++)
    {
        if (Size <= SystemHeapClassSizes[CacheIndex])
        {
            FoundHeapCache = TRUE;
            CacheClass = CacheIndex;
        }
    }

    Status = SystemSlabAllocate(SystemHeapCaches[CacheClass], Buffer);

Cleanup:
    return Status;
}

static STATUS API SystemHeapAllocateLarge(OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;
    UINT64 PageCount = 0;
    UINT64 MappedPages = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;
    VIRTUAL_ADDRESS ResultAddress = 0;

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"AllocateLarge: buffer output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Size <= SYSTEM_HEAP_LARGEST_SMALL_SIZE)
    {
        LOG_ERROR(u"AllocateLarge: size %u is not above %u", Size, SYSTEM_HEAP_LARGEST_SMALL_SIZE);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageCount = Size / SYSTEM_MEMORY_PAGE_SIZE;
    if (0 != (Size % SYSTEM_MEMORY_PAGE_SIZE))
    {
        PageCount = PageCount + 1;
    }

    Status = SystemVirtualRangeAllocate(SystemHeapRegion, &ResultAddress, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AllocateLarge: no range of %u pages for %u bytes, status %x", PageCount, Size, Status);
        goto Cleanup;
    }

    while ((MappedPages < PageCount) && (E_OK == Status))
    {
        PagePhysicalAddress = 0;
        Status = SystemPhysicalMemoryAllocatePages(&PagePhysicalAddress, 1);
        if (E_OK == Status)
        {
            Status = SystemVirtualMemoryMapPages
            (
                SystemHeapKernelSpace,
                ResultAddress + (MappedPages * SYSTEM_MEMORY_PAGE_SIZE),
                PagePhysicalAddress,
                1,
                SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
                MemoryCacheWriteBack
            );
            if (E_OK == Status)
            {
                MappedPages = MappedPages + 1;
            }
            else
            {
                (VOID) SystemPhysicalMemoryFreePages(&PagePhysicalAddress);
            }
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"AllocateLarge: %u bytes: page %u of %u failed with status %x, undoing", Size, MappedPages, PageCount, Status);
        if ((0 == MappedPages) || (E_OK == SystemHeapReleasePages(ResultAddress, MappedPages)))
        {
            (VOID) SystemVirtualRangeFree(SystemHeapRegion, &ResultAddress);
        }
        goto Cleanup;
    }

    *Buffer = (VOID *)ResultAddress;

Cleanup:
    return Status;
}

static STATUS API SystemHeapFreeSmall(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    BOOLEAN FoundHeapCache = FALSE;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"FreeSmall: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Buffer) || (NULL_PTR == *Buffer))
    {
        LOG_ERROR(u"FreeSmall: buffer pointer or buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 CacheIndex = 0; (CacheIndex < SYSTEM_HEAP_SIZE_CLASS_COUNT) && (FALSE == FoundHeapCache); CacheIndex ++)
    {
        if (Cache == SystemHeapCaches[CacheIndex])
        {
            FoundHeapCache = TRUE;
        }
    }

    if (FALSE == FoundHeapCache)
    {
        LOG_ERROR(u"FreeSmall: %x belongs to a cache that is not the heap's", (UINT64)*Buffer);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFree(Cache, Buffer);

Cleanup:
    return Status;
}

static STATUS API SystemHeapFreeLarge(IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS Address = 0;
    VIRTUAL_ADDRESS PageAddress = 0;
    UINT64 PageCount = 0;

    if ((NULL_PTR == Buffer) || (NULL_PTR == *Buffer))
    {
        LOG_ERROR(u"FreeLarge: buffer pointer or buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Address = (VIRTUAL_ADDRESS)*Buffer;
    Status = SystemVirtualRangeGetPageCount(SystemHeapRegion, Address, &PageCount);
    if (E_NOT_FOUND == Status)
    {
        LOG_ERROR(u"FreeLarge: %x is not a heap buffer", Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"FreeLarge: finding the range of buffer %x failed with status %x", Address, Status);
        goto Cleanup;
    }

    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex ++)
    {
        PageAddress = Address + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        if (E_OK != SystemVirtualMemoryQuery(SystemHeapKernelSpace, PageAddress, NULL_PTR, NULL_PTR, NULL_PTR))
        {
            LOG_ERROR(u"FreeLarge: page %u of buffer %x is not mapped, nothing is freed", PageIndex, Address);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    Status = SystemHeapReleasePages(Address, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FreeLarge: buffer %x could not be taken apart, its range is kept", Address);
        goto Cleanup;
    }

    Status = SystemVirtualRangeFree(SystemHeapRegion, &Address);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FreeLarge: giving back the range of buffer %x failed with status %x", (UINT64)*Buffer, Status);
        goto Cleanup;
    }

    *Buffer = NULL_PTR;

Cleanup:
    return Status;
}

static STATUS API SystemHeapReleasePages(IN VIRTUAL_ADDRESS Address, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    STATUS PageStatus = E_OK;
    VIRTUAL_ADDRESS PageAddress = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;

    if ((0 == Address) || (0 != (Address % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"ReleasePages: address %x is 0 or not page aligned", Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"ReleasePages: page count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex ++)
    {
        PageAddress = Address + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        PagePhysicalAddress = 0;
        PageStatus = SystemVirtualMemoryQuery(SystemHeapKernelSpace, PageAddress, &PagePhysicalAddress, NULL_PTR, NULL_PTR);
        if (E_OK != PageStatus)
        {
            LOG_ERROR(u"ReleasePages: page %x: reading its frame failed with status %x", PageAddress, PageStatus);
            Status = E_NOT_OK;
        }
        else
        {
            PageStatus = SystemVirtualMemoryUnmapPages(SystemHeapKernelSpace, PageAddress, 1);
            if (E_OK != PageStatus)
            {
                LOG_ERROR(u"ReleasePages: page %x: unmapping failed with status %x, its frame is kept", PageAddress, PageStatus);
                Status = E_NOT_OK;
            }
            else
            {
                PageStatus = SystemPhysicalMemoryFreePages(&PagePhysicalAddress);
                if (E_OK != PageStatus)
                {
                    LOG_ERROR(u"ReleasePages: page %x: freeing frame %x failed with status %x", PageAddress, PagePhysicalAddress, PageStatus);
                    Status = E_NOT_OK;
                }
            }
        }
    }

Cleanup:
    return Status;
}
