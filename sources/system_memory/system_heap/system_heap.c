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

#include "utils.h"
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
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_HEAP
{
    SYSTEM_SLAB_ARENA *Arena;
    SYSTEM_VIRTUAL_RANGE_REGION *Region;
    SYSTEM_SLAB_CACHE *Caches[SYSTEM_HEAP_SIZE_CLASS_COUNT];
} SYSTEM_HEAP;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static CONST CHAR16 *CONST SystemHeapClassTags[SYSTEM_HEAP_SIZE_CLASS_COUNT] =
{
    u"H016", u"H032", u"H064", u"H128", u"H256", u"H512", u"H1KB", u"H2KB"
};

static CONST UINT32 SystemHeapClassSizes[SYSTEM_HEAP_SIZE_CLASS_COUNT] =
{
    16, 32, 64, 128, 256, 512, 1024, 2048
};

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemHeapKernelSpace = NULL_PTR;

static SYSTEM_SLAB_CACHE *SystemHeapRecordCache = NULL_PTR;

static SYSTEM_HEAP *SystemHeapKernelHeap = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemHeapCheckHeap(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_HEAP *Heap);

static STATUS API SystemHeapAllocateSmall(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size);

static STATUS API SystemHeapAllocateLarge(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size);

static STATUS API SystemHeapFreeSmall(IN SYSTEM_HEAP *Heap, IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Buffer);

static STATUS API SystemHeapFreeLarge(IN SYSTEM_HEAP *Heap, IN OUT VOID **Buffer);

static STATUS API SystemHeapReleasePages(IN VIRTUAL_ADDRESS Address, IN UINT64 PageCount);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemHeapInit(VOID)
{
    STATUS Status = E_OK;
    BOOLEAN IsUndoNeeded = FALSE;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE_REGION *NewRegion = NULL_PTR;

    if (NULL_PTR != SystemHeapRecordCache)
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

    Status = SystemVirtualMemoryGetKernelSpace(&SystemHeapKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemHeapRecordCache, Arena, u"HEAP", sizeof(SYSTEM_HEAP));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the heap record cache failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate(&NewRegion, SYSTEM_HEAP_REGION_BASE, SYSTEM_HEAP_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the heap region failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemHeapCreate(&SystemHeapKernelHeap, Arena, NewRegion);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the kernel heap failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    if ((E_OK != Status) && (TRUE == IsUndoNeeded))
    {
        SystemHeapKernelHeap = NULL_PTR;

        if (NULL_PTR != NewRegion)
        {
            (VOID) SystemVirtualRangeRegionDestroy(&NewRegion);
            NewRegion = NULL_PTR;
        }

        if (NULL_PTR != SystemHeapRecordCache)
        {
            (VOID) SystemSlabCacheDestroy(&SystemHeapRecordCache);
            SystemHeapRecordCache = NULL_PTR;
        }

        SystemHeapKernelSpace = NULL_PTR;
    }

    return Status;
}

STATUS API SystemHeapAllocate(OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;

    if (NULL_PTR == SystemHeapKernelHeap)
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

    Status = SystemHeapAllocateFrom(SystemHeapKernelHeap, Buffer, Size);

Cleanup:
    return Status;
}

STATUS API SystemHeapFree(IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;

    if (NULL_PTR == SystemHeapKernelHeap)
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

    Status = SystemHeapFreeTo(SystemHeapKernelHeap, Buffer);

Cleanup:
    return Status;
}

STATUS API SystemHeapCreate(OUT SYSTEM_HEAP **Heap, IN SYSTEM_SLAB_ARENA *Arena, IN SYSTEM_VIRTUAL_RANGE_REGION *Region)
{
    STATUS Status = E_OK;
    SYSTEM_HEAP *NewHeap = NULL_PTR;
    UINT64 LiveAddress = 0;
    UINT64 LivePageCount = 0;
    UINT64 CacheFailedIndex = 0;
    BOOLEAN IsUndoNeeded = FALSE;

    if (NULL_PTR == SystemHeapRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"Create: heap output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Heap)
    {
        LOG_ERROR(u"Create: heap output is not NULL on entry: %x", (UINT64)*Heap);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Arena) || (NULL_PTR == Region))
    {
        LOG_ERROR(u"Create: arena %x or region %x is NULL", (UINT64)Arena, (UINT64)Region);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindNextLive(Region, 0, &LiveAddress, &LivePageCount);
    if (E_OK == Status)
    {
        LOG_ERROR(u"Create: region %x is already in use at %x", (UINT64)Region, LiveAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }
    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"Create: looking for ranges in region %x failed with status %x", (UINT64)Region, Status);
        goto Cleanup;
    }

    IsUndoNeeded = TRUE;
    Status = SystemSlabAllocate(SystemHeapRecordCache, (VOID **)&NewHeap);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the heap record failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(NewHeap, 0, sizeof(*NewHeap));
    NewHeap->Arena = Arena;
    NewHeap->Region = Region;

    for (UINT64 CacheIndex = 0; CacheIndex < SYSTEM_HEAP_SIZE_CLASS_COUNT; CacheIndex ++)
    {
        Status = SystemSlabCacheCreate
        (
            &NewHeap->Caches[CacheIndex],
            Arena,
            SystemHeapClassTags[CacheIndex],
            SystemHeapClassSizes[CacheIndex]
        );
        if (E_OK != Status)
        {
            LOG_ERROR(u"Create: creating cache %s of %u bytes failed with status %x", SystemHeapClassTags[CacheIndex], (UINT64)SystemHeapClassSizes[CacheIndex], Status);
            CacheFailedIndex = CacheIndex;
            goto Cleanup;
        }
    }

    *Heap = NewHeap;

Cleanup:
    if ((E_OK != Status) && (TRUE == IsUndoNeeded))
    {
        for (UINT64 CacheIndex = 0; CacheIndex < CacheFailedIndex; CacheIndex ++)
        {
            (VOID) SystemSlabCacheDestroy(&NewHeap->Caches[CacheIndex]);
        }
        if (NULL_PTR != NewHeap)
        {
            (VOID) SystemSlabFree(SystemHeapRecordCache, (VOID **)&NewHeap);
        }
    }

    return Status;
}

STATUS API SystemHeapDestroy(IN OUT SYSTEM_HEAP **Heap)
{
    STATUS Status = E_OK;
    STATUS BufferStatus = E_OK;
    STATUS FindStatus = E_OK;
    VIRTUAL_ADDRESS PreviousAddress = 0;
    VIRTUAL_ADDRESS Address = 0;
    UINT64 PageCount = 0;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"Destroy: heap pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Heap)
    {
        LOG_ERROR(u"Destroy: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemHeapCheckHeap(u"Destroy", *Heap);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemHeapKernelHeap == *Heap)
    {
        LOG_ERROR(u"Destroy: the kernel's heap is never destroyed");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    FindStatus = SystemVirtualRangeFindNextLive((*Heap)->Region, 0, &Address, &PageCount);
    while (E_OK == FindStatus)
    {
        PreviousAddress = Address;
        BufferStatus = SystemHeapReleasePages(Address, PageCount);
        if (E_OK == BufferStatus)
        {
            BufferStatus = SystemVirtualRangeFree((*Heap)->Region, &Address);
        }

        if (E_OK != BufferStatus)
        {
            LOG_ERROR(u"Destroy: buffer %x of %u pages could not be taken apart, status %x", PreviousAddress, PageCount, BufferStatus);
            Status = E_NOT_OK;
        }

        Address = 0;
        FindStatus = SystemVirtualRangeFindNextLive((*Heap)->Region, PreviousAddress, &Address, &PageCount);
    }

    if ((E_OK != Status) || (E_NOT_FOUND != FindStatus))
    {
        LOG_ERROR(u"Destroy: heap %x still holds buffers, it stays", (UINT64)*Heap);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemSlabFree(SystemHeapRecordCache, (VOID **)Heap);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: freeing the heap record failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemHeapAllocateFrom(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"AllocateFrom: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemHeapCheckHeap(u"AllocateFrom", Heap);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"AllocateFrom: buffer output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Buffer)
    {
        LOG_ERROR(u"AllocateFrom: buffer output is not NULL on entry: %x", (UINT64)*Buffer);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Size)
    {
        LOG_ERROR(u"AllocateFrom: size is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Size <= SYSTEM_HEAP_LARGEST_SMALL_SIZE)
    {
        Status = SystemHeapAllocateSmall(Heap, Buffer, Size);
    }
    else
    {
        Status = SystemHeapAllocateLarge(Heap, Buffer, Size);
    }

Cleanup:
    return Status;
}

STATUS API SystemHeapFreeTo(IN SYSTEM_HEAP *Heap, IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_CACHE *Cache = NULL_PTR;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"FreeTo: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemHeapCheckHeap(u"FreeTo", Heap);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"FreeTo: buffer pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Buffer)
    {
        LOG_ERROR(u"FreeTo: buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindCache(Heap->Arena, *Buffer, &Cache);
    if (E_NOT_FOUND == Status)
    {
        Status = SystemHeapFreeLarge(Heap, Buffer);
    }
    else if (E_OK == Status)
    {
        Status = SystemHeapFreeSmall(Heap, Cache, Buffer);
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemHeapCheckHeap(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_HEAP *Heap)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckHeap: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemHeapRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"%s: heap is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemHeapRecordCache, Heap);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a live heap", FunctionName, (UINT64)Heap);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemHeapAllocateSmall(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;
    BOOLEAN FoundHeapCache = FALSE;
    UINT64 CacheClass = 0;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"AllocateSmall: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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

    Status = SystemSlabAllocate(Heap->Caches[CacheClass], Buffer);

Cleanup:
    return Status;
}

static STATUS API SystemHeapAllocateLarge(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size)
{
    STATUS Status = E_OK;
    UINT64 PageCount = 0;
    UINT64 MappedPages = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;
    VIRTUAL_ADDRESS ResultAddress = 0;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"AllocateLarge: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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

    Status = SystemVirtualRangeAllocate(Heap->Region, &ResultAddress, PageCount);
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
            (VOID) SystemVirtualRangeFree(Heap->Region, &ResultAddress);
        }
        goto Cleanup;
    }

    *Buffer = (VOID *)ResultAddress;

Cleanup:
    return Status;
}

static STATUS API SystemHeapFreeSmall(IN SYSTEM_HEAP *Heap, IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    BOOLEAN FoundHeapCache = FALSE;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"FreeSmall: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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
        if (Cache == Heap->Caches[CacheIndex])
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

static STATUS API SystemHeapFreeLarge(IN SYSTEM_HEAP *Heap, IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS Address = 0;
    VIRTUAL_ADDRESS PageAddress = 0;
    UINT64 PageCount = 0;

    if (NULL_PTR == Heap)
    {
        LOG_ERROR(u"FreeLarge: heap is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Buffer) || (NULL_PTR == *Buffer))
    {
        LOG_ERROR(u"FreeLarge: buffer pointer or buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Address = (VIRTUAL_ADDRESS)*Buffer;
    Status = SystemVirtualRangeGetPageCount(Heap->Region, Address, &PageCount);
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

    Status = SystemVirtualRangeFree(Heap->Region, &Address);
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
        if (E_NOT_FOUND == PageStatus)
        {
            LOG_WARNING(u"ReleasePages: page %x is already gone", PageAddress);
        }
        else if (E_OK != PageStatus)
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
