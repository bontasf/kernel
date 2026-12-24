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

#include "system_slab.h"

#include "utils.h"
#include "system_physical_memory.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_SLAB"

#define SYSTEM_SLAB_HEADER_SIZE                 (64ULL)
#define SYSTEM_SLAB_OBJECT_ALIGNMENT            (16ULL)
#define SYSTEM_SLAB_LARGEST_OBJECT_SIZE         (2048ULL)
#define SYSTEM_SLAB_LARGEST_SMALL_OBJECT_SIZE   (512ULL)
#define SYSTEM_SLAB_SMALL_OBJECT_SLAB_ORDER     (0U)
#define SYSTEM_SLAB_LARGE_OBJECT_SLAB_ORDER     (2U)
#define SYSTEM_SLAB_BITMAP_WORDS                (4ULL)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_SLAB SYSTEM_SLAB;

typedef struct _SYSTEM_SLAB
{
    SYSTEM_SLAB_CACHE *Cache;
    SYSTEM_SLAB *Next;
    SYSTEM_SLAB *Previous;
    UINT16 FreeCount;
    UINT16 Reserved0;
    UINT32 Reserved1;
    UINT64 FreeBitmap[SYSTEM_SLAB_BITMAP_WORDS];
} SYSTEM_SLAB;

COMPILE_ASSERT(sizeof(SYSTEM_SLAB) == SYSTEM_SLAB_HEADER_SIZE, SYSTEM_SLAB_HEADER_IS_64_BYTES);

/* The most objects a slab holds: the smallest object in a one-page slab */
COMPILE_ASSERT(((4096ULL - SYSTEM_SLAB_HEADER_SIZE) / SYSTEM_SLAB_OBJECT_ALIGNMENT) <= (SYSTEM_SLAB_BITMAP_WORDS * 64ULL), SYSTEM_SLAB_BITMAP_HOLDS_EVERY_OBJECT);

typedef struct _SYSTEM_SLAB_CACHE
{
    CHAR16 Tag[SYSTEM_SLAB_TAG_LENGTH];
    UINT32 ObjectSize;
    UINT16 ObjectsPerSlab;
    UINT8 SlabOrder;
    UINT8 Reserved0;
    UINT64 LockReserved;
    SYSTEM_SLAB *Partial;
    SYSTEM_SLAB *Full;
    SYSTEM_SLAB *Empty;
    UINT64 InUse;
    UINT64 SlabCount;
} SYSTEM_SLAB_CACHE;

COMPILE_ASSERT((sizeof(SYSTEM_SLAB_CACHE) % SYSTEM_SLAB_OBJECT_ALIGNMENT) == 0, SYSTEM_SLAB_CACHE_RECORD_IS_ALIGNED);

COMPILE_ASSERT(((4096ULL - SYSTEM_SLAB_HEADER_SIZE) / SYSTEM_SLAB_LARGEST_SMALL_OBJECT_SIZE) >= 2, SYSTEM_SLAB_SMALL_SLAB_HOLDS_TWO_OBJECTS);
COMPILE_ASSERT((((4096ULL << SYSTEM_SLAB_LARGE_OBJECT_SLAB_ORDER) - SYSTEM_SLAB_HEADER_SIZE) / SYSTEM_SLAB_LARGEST_OBJECT_SIZE) >= 2, SYSTEM_SLAB_LARGE_SLAB_HOLDS_TWO_OBJECTS);

typedef enum _SYSTEM_SLAB_SOURCE
{
    SystemSlabSourceNew,
    SystemSlabSourcePartial,
    SystemSlabSourceEmpty
} SYSTEM_SLAB_SOURCE;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE SystemSlabCacheOfCaches =
{
    .Tag = { 0 },
    .ObjectSize = 0
};

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemSlabCheckCache(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_SLAB_CACHE *Cache);

static STATUS API SystemSlabGetSlabSize(IN CONST SYSTEM_SLAB_CACHE *Cache, OUT UINT64 *SlabSize);

static STATUS API SystemSlabGrow(IN SYSTEM_SLAB_CACHE *Cache, OUT SYSTEM_SLAB **Slab);

static STATUS API SystemSlabShrink(IN SYSTEM_SLAB_CACHE *Cache, IN OUT SYSTEM_SLAB **Slab);

static STATUS API SystemSlabListInsert(IN OUT SYSTEM_SLAB **List, IN SYSTEM_SLAB *Slab);

static STATUS API SystemSlabListRemove(IN OUT SYSTEM_SLAB **List, IN SYSTEM_SLAB *Slab);

static STATUS API SystemSlabTakeObject(IN SYSTEM_SLAB_CACHE *Cache, IN SYSTEM_SLAB *Slab, OUT VOID **Object);

static STATUS API SystemSlabFindObject
(
    IN SYSTEM_SLAB_CACHE *Cache,
    IN CONST VOID *Object,
    OUT SYSTEM_SLAB **Slab,
    OUT UINT64 *Index
);

static STATUS API SystemSlabAllocateObject(IN SYSTEM_SLAB_CACHE *Cache, OUT VOID **Object);

static STATUS API SystemSlabFreeObject(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Object);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemSlabInit(VOID)
{
    STATUS Status = E_OK;
    UINT64 SlabSize = 0;

    if (0 != SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    MemorySet(&SystemSlabCacheOfCaches, 0, sizeof(SystemSlabCacheOfCaches));
    MemoryCopy(u"SLAB", SystemSlabCacheOfCaches.Tag, SYSTEM_SLAB_TAG_LENGTH * sizeof(*SystemSlabCacheOfCaches.Tag));
    SystemSlabCacheOfCaches.SlabOrder = SYSTEM_SLAB_SMALL_OBJECT_SLAB_ORDER;
    SystemSlabCacheOfCaches.ObjectSize = sizeof(SYSTEM_SLAB_CACHE);
    SlabSize = SYSTEM_MEMORY_PAGE_SIZE << SystemSlabCacheOfCaches.SlabOrder;
    SystemSlabCacheOfCaches.ObjectsPerSlab = (SlabSize - sizeof(SYSTEM_SLAB)) / SystemSlabCacheOfCaches.ObjectSize;

Cleanup:
    return Status;
}

STATUS API SystemSlabCacheCreate
(
    OUT SYSTEM_SLAB_CACHE **Cache,
    IN CONST CHAR16 *Tag,
    IN UINT32 ObjectSize
)
{
    STATUS Status = E_OK;
    VOID *NewRecord = NULL_PTR;
    SYSTEM_SLAB_CACHE *NewCache = NULL_PTR;
    UINT64 RoundedSize = 0;
    UINT8 SlabOrder = SYSTEM_SLAB_SMALL_OBJECT_SLAB_ORDER;

    if (0 == SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"CacheCreate: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"CacheCreate: cache output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Cache)
    {
        LOG_ERROR(u"CacheCreate: cache output is not NULL on entry: %x", (UINT64)*Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Tag)
    {
        LOG_ERROR(u"CacheCreate: tag is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 TagIndex = 0; TagIndex < SYSTEM_SLAB_TAG_LENGTH; TagIndex ++)
    {
        if ((Tag[TagIndex] < 0x20) || (Tag[TagIndex] > 0x7E))
        {
            LOG_ERROR(u"CacheCreate: tag character %u is %x, it must be printable", TagIndex, (UINT64)Tag[TagIndex]);
            Status = E_INVALID_PARAMETER;
            goto Cleanup;
        }
    }

    if ((0 == ObjectSize) || (ObjectSize > SYSTEM_SLAB_LARGEST_OBJECT_SIZE))
    {
        LOG_ERROR(u"CacheCreate: object size %u is 0 or above %u", (UINT64)ObjectSize, SYSTEM_SLAB_LARGEST_OBJECT_SIZE);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    RoundedSize = (ObjectSize + 0xFULL) & (~0xFULL);
    if (RoundedSize > SYSTEM_SLAB_LARGEST_SMALL_OBJECT_SIZE)
    {
        SlabOrder = SYSTEM_SLAB_LARGE_OBJECT_SLAB_ORDER;
    }

    Status = SystemSlabAllocateObject(&SystemSlabCacheOfCaches, &NewRecord);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    NewCache = (SYSTEM_SLAB_CACHE *)NewRecord;
    MemoryCopy(Tag, NewCache->Tag, SYSTEM_SLAB_TAG_LENGTH * sizeof(*NewCache->Tag));
    NewCache->ObjectSize = RoundedSize;
    NewCache->SlabOrder = SlabOrder;
    NewCache->ObjectsPerSlab = ((SYSTEM_MEMORY_PAGE_SIZE << SlabOrder) - sizeof(SYSTEM_SLAB)) / RoundedSize;
    NewCache->InUse = 0;
    NewCache->Full = NULL_PTR;
    NewCache->Partial = NULL_PTR;
    NewCache->Empty = NULL_PTR;

    *Cache = NewCache;

Cleanup:
    return Status;
}

STATUS API SystemSlabCacheDestroy(IN OUT SYSTEM_SLAB_CACHE **Cache)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    VOID *Record = NULL_PTR;
    UINT64 OldSize = 0;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"CacheDestroy: cache pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckCache(u"CacheDestroy", *Cache);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != (*Cache)->InUse)
    {
        LOG_ERROR(u"CacheDestroy: cache %x still has %u objects in use", (UINT64)*Cache, (*Cache)->InUse);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != (*Cache)->Full)
    {
        LOG_ERROR(u"CacheDestroy: cache %x has no object in use but a full slab %x", (UINT64)*Cache, (UINT64)(*Cache)->Full);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Slab = (*Cache)->Partial;
    while (NULL_PTR != Slab)
    {
        Status = SystemSlabListRemove(&(*Cache)->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        Status = SystemSlabShrink(*Cache, &Slab);
        if (E_OK != Status)
        {
            (VOID) SystemSlabListInsert(&(*Cache)->Partial, Slab);
            goto Cleanup;
        }

        Slab = (*Cache)->Partial;
    }

    Slab = (*Cache)->Empty;
    while (NULL_PTR != Slab)
    {
        Status = SystemSlabListRemove(&(*Cache)->Empty, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        Status = SystemSlabShrink(*Cache, &Slab);
        if (E_OK != Status)
        {
            (VOID) SystemSlabListInsert(&(*Cache)->Empty, Slab);
            goto Cleanup;
        }

        Slab = (*Cache)->Empty;
    }

    if (0 != (*Cache)->SlabCount)
    {
        LOG_ERROR(u"CacheDestroy: cache %x still counts %u slabs after giving all back", (UINT64)*Cache, (*Cache)->SlabCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    OldSize = (*Cache)->ObjectSize;
    (*Cache)->ObjectSize = 0;
    Record = *Cache;
    Status = SystemSlabFreeObject(&SystemSlabCacheOfCaches, &Record);
    if (E_OK != Status)
    {
        (*Cache)->ObjectSize = OldSize;
        goto Cleanup;
    }

    *Cache = NULL_PTR;

Cleanup:
    return Status;
}

STATUS API SystemSlabAllocate(IN SYSTEM_SLAB_CACHE *Cache, OUT VOID **Object)
{
    STATUS Status = E_OK;

    Status = SystemSlabCheckCache(u"Allocate", Cache);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"Allocate: object output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Object)
    {
        LOG_ERROR(u"Allocate: object output is not NULL on entry: %x", (UINT64)*Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabAllocateObject(Cache, Object);

Cleanup:
    return Status;
}

STATUS API SystemSlabCheckObject(IN SYSTEM_SLAB_CACHE *Cache, IN CONST VOID *Object)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    UINT64 Index = 0;

    Status = SystemSlabCheckCache(u"CheckObject", Cache);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"CheckObject: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindObject(Cache, Object, &Slab, &Index);

Cleanup:
    return Status;
}

STATUS API SystemSlabFree(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Object)
{
    STATUS Status = E_OK;

    Status = SystemSlabCheckCache(u"Free", Cache);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"Free: object pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Object)
    {
        LOG_ERROR(u"Free: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFreeObject(Cache, Object);

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemSlabCheckCache(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_SLAB_CACHE *Cache)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    UINT64 Index = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckCache: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"%s: cache is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindObject(&SystemSlabCacheOfCaches, Cache, &Slab, &Index);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a live cache", FunctionName, (UINT64)Cache);
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"%s: cache %x is not created", FunctionName, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemSlabGetSlabSize(IN CONST SYSTEM_SLAB_CACHE *Cache, OUT UINT64 *SlabSize)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"GetSlabSize: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((SYSTEM_SLAB_SMALL_OBJECT_SLAB_ORDER != Cache->SlabOrder) && (SYSTEM_SLAB_LARGE_OBJECT_SLAB_ORDER != Cache->SlabOrder))
    {
        LOG_ERROR(u"GetSlabSize: cache %x has slab order %u", (UINT64)Cache, (UINT64)Cache->SlabOrder);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SlabSize)
    {
        LOG_ERROR(u"GetSlabSize: slab size output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *SlabSize)
    {
        LOG_ERROR(u"GetSlabSize: slab size output is not 0 on entry: %u", *SlabSize);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *SlabSize = (SYSTEM_MEMORY_PAGE_SIZE << Cache->SlabOrder);

Cleanup:
    return Status;
}

static STATUS API SystemSlabGrow(IN SYSTEM_SLAB_CACHE *Cache, OUT SYSTEM_SLAB **Slab)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS FramePhysicalAddress = 0;
    SYSTEM_SLAB *NewSlab = NULL_PTR;
    UINT16 RemainingObjectPerSlab = 0;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"Grow: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"Grow: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"Grow: slab output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Slab)
    {
        LOG_ERROR(u"Grow: slab output is not NULL on entry: %x", (UINT64)*Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryAllocatePages(&FramePhysicalAddress, (1 << Cache->SlabOrder));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    NewSlab = (SYSTEM_SLAB *)PhysicalToVirtual(FramePhysicalAddress);
    NewSlab->Cache = Cache;
    NewSlab->Next = NULL_PTR;
    NewSlab->Previous = NULL_PTR;
    NewSlab->FreeCount = Cache->ObjectsPerSlab;
    RemainingObjectPerSlab = NewSlab->FreeCount;
    for (UINT8 FreeBitmapIndex = 0; FreeBitmapIndex < SYSTEM_SLAB_BITMAP_WORDS; FreeBitmapIndex ++)
    {
        if (RemainingObjectPerSlab < 64)
        {
            NewSlab->FreeBitmap[FreeBitmapIndex] = (1ULL << RemainingObjectPerSlab) - 1;
            RemainingObjectPerSlab = 0;
        }
        else
        {
            NewSlab->FreeBitmap[FreeBitmapIndex] = 0xFFFFFFFFFFFFFFFF;
            RemainingObjectPerSlab = RemainingObjectPerSlab - 64;
        }
    }

    Cache->SlabCount = Cache->SlabCount + 1;
    *Slab = NewSlab;

Cleanup:
    return Status;
}

static STATUS API SystemSlabShrink(IN SYSTEM_SLAB_CACHE *Cache, IN OUT SYSTEM_SLAB **Slab)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS FramePhysicalAddress = 0;
    UINT64 PageCount = 0;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"Shrink: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"Shrink: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"Shrink: slab pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Slab)
    {
        LOG_ERROR(u"Shrink: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Cache != (*Slab)->Cache)
    {
        LOG_ERROR(u"Shrink: slab %x belongs to cache %x, not %x", (UINT64)*Slab, (UINT64)(*Slab)->Cache, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Cache->ObjectsPerSlab != (*Slab)->FreeCount)
    {
        LOG_ERROR(u"Shrink: slab %x still has %u objects in use", (UINT64)*Slab, (UINT64)(Cache->ObjectsPerSlab - (*Slab)->FreeCount));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((*Slab == Cache->Partial) || (*Slab == Cache->Full) || (*Slab == Cache->Empty) || (NULL_PTR != (*Slab)->Next) || (NULL_PTR != (*Slab)->Previous))
    {
        LOG_ERROR(u"Shrink: slab %x is still on a list", (UINT64)*Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    FramePhysicalAddress = VirtualToPhysical((VIRTUAL_ADDRESS)(*Slab));
    Status = SystemPhysicalMemoryGetBlockPageCount(FramePhysicalAddress, &PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (PageCount != (1ULL << Cache->SlabOrder))
    {
        LOG_ERROR(u"Shrink: slab %x is a block of %u pages, not %u", (UINT64)*Slab, PageCount, 1ULL << Cache->SlabOrder);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    (*Slab)->Cache = NULL_PTR;
    Status = SystemPhysicalMemoryFreePages(&FramePhysicalAddress);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Shrink: freeing slab %x failed with status %x", (UINT64)*Slab, Status);
        (*Slab)->Cache = Cache;
        goto Cleanup;
    }
    Cache->SlabCount = Cache->SlabCount - 1;
    *Slab = NULL_PTR;

Cleanup:
    return Status;
}

static STATUS API SystemSlabListInsert(IN OUT SYSTEM_SLAB **List, IN SYSTEM_SLAB *Slab)
{
    STATUS Status = E_OK;

    if (NULL_PTR == List)
    {
        LOG_ERROR(u"ListInsert: list is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"ListInsert: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((*List == Slab) || (NULL_PTR != Slab->Next) || (NULL_PTR != Slab->Previous))
    {
        LOG_ERROR(u"ListInsert: slab %x is already on a list", (UINT64)Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *List)
    {
        Slab->Previous = NULL_PTR;
        Slab->Next = NULL_PTR;
        *List = Slab;
    }
    else
    {
        Slab->Next = *List;
        Slab->Previous = (*List)->Previous;
        (*List)->Previous = Slab;
        *List = Slab;
    }

Cleanup:
    return Status;
}

static STATUS API SystemSlabListRemove(IN OUT SYSTEM_SLAB **List, IN SYSTEM_SLAB *Slab)
{
    STATUS Status = E_OK;

    if (NULL_PTR == List)
    {
        LOG_ERROR(u"ListRemove: list is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *List)
    {
        LOG_ERROR(u"ListRemove: list is empty");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"ListRemove: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Slab->Previous) && (*List != Slab))
    {
        LOG_ERROR(u"ListRemove: slab %x is not on this list", (UINT64)Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (*List == Slab)
    {
        if (NULL_PTR != Slab->Next)
        {
            Slab->Next->Previous = NULL_PTR;
        }
        *List = Slab->Next;
    }
    else
    {
        Slab->Previous->Next = Slab->Next;
        if (NULL_PTR != Slab->Next)
        {
            Slab->Next->Previous = Slab->Previous;
        }
    }

    Slab->Next = NULL_PTR;
    Slab->Previous = NULL_PTR;

Cleanup:
    return Status;
}

static STATUS API SystemSlabTakeObject(IN SYSTEM_SLAB_CACHE *Cache, IN SYSTEM_SLAB *Slab, OUT VOID **Object)
{
    STATUS Status = E_OK;
    BOOLEAN FoundFreeSlot = FALSE;
    UINT8 FoundBitmapIndex = 0;
    UINT8 FoundBitIndex = 0;
    UINT32 FoundIndex = 0;
    UINT64 ObjectAddress = 0;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"TakeObject: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"TakeObject: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"TakeObject: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Cache != Slab->Cache)
    {
        LOG_ERROR(u"TakeObject: slab %x belongs to cache %x, not %x", (UINT64)Slab, (UINT64)Slab->Cache, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Slab->FreeCount)
    {
        LOG_ERROR(u"TakeObject: slab %x has no free object", (UINT64)Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"TakeObject: object output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Object)
    {
        LOG_ERROR(u"TakeObject: object output is not NULL on entry: %x", (UINT64)*Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT8 FreeBitmapIndex = 0; ((FreeBitmapIndex < SYSTEM_SLAB_BITMAP_WORDS) && (FALSE == FoundFreeSlot)); FreeBitmapIndex ++)
    {
        if (0 != Slab->FreeBitmap[FreeBitmapIndex])
        {
            FoundBitmapIndex = FreeBitmapIndex;
            FoundBitIndex = CountTrailingZeros(Slab->FreeBitmap[FreeBitmapIndex]);
            FoundFreeSlot = TRUE;
        }
    }

    if (FALSE == FoundFreeSlot)
    {
        LOG_ERROR(u"TakeObject: slab %x reports %u free objects but its bitmap is empty", (UINT64)Slab, (UINT64)Slab->FreeCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    FoundIndex = (FoundBitmapIndex * 64) + FoundBitIndex;
    if (FoundIndex >= Cache->ObjectsPerSlab)
    {
        LOG_ERROR(u"TakeObject: slab %x has bit %u set, past its last object %u", (UINT64)Slab, (UINT64)FoundIndex, (UINT64)(Cache->ObjectsPerSlab - 1));
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Slab->FreeBitmap[FoundBitmapIndex] = (Slab->FreeBitmap[FoundBitmapIndex] & (~(1ULL << FoundBitIndex)));
    Slab->FreeCount = Slab->FreeCount - 1;

    ObjectAddress = (UINT64)Slab + sizeof(SYSTEM_SLAB) + (FoundIndex * Cache->ObjectSize);
    MemorySet((VOID *)ObjectAddress, 0, Cache->ObjectSize);
    *Object = (VOID *)ObjectAddress;
Cleanup:
    return Status;
}

static STATUS API SystemSlabFindObject
(
    IN SYSTEM_SLAB_CACHE *Cache,
    IN CONST VOID *Object,
    OUT SYSTEM_SLAB **Slab,
    OUT UINT64 *Index
)
{
    STATUS Status = E_OK;
    UINT64 SlabSize = 0;
    UINT64 SlabAddress = 0;
    UINT64 PageCount = 0;
    SYSTEM_SLAB *FoundSlab = NULL_PTR;
    UINT64 ObjectOffset = 0;
    UINT64 ObjectIndex = 0;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"FindObject: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"FindObject: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"FindObject: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"FindObject: slab output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Slab)
    {
        LOG_ERROR(u"FindObject: slab output is not NULL on entry: %x", (UINT64)*Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Index)
    {
        LOG_ERROR(u"FindObject: index output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *Index)
    {
        LOG_ERROR(u"FindObject: index output is not 0 on entry: %u", *Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabGetSlabSize(Cache, &SlabSize);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    SlabAddress = ((UINT64)Object) - (((UINT64)Object) % SlabSize);
    Status = SystemPhysicalMemoryGetBlockPageCount(VirtualToPhysical(SlabAddress), &PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FindObject: %x is not in a slab of cache %x, block lookup status %x", (UINT64)Object, (UINT64)Cache, Status);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((1ULL << Cache->SlabOrder) != PageCount)
    {
        LOG_ERROR(u"FindObject: %x is in a block of %u pages, a slab of cache %x has %u", (UINT64)Object, PageCount, (UINT64)Cache, 1ULL << Cache->SlabOrder);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    FoundSlab = (SYSTEM_SLAB *)SlabAddress;
    if (FoundSlab->Cache != Cache)
    {
        LOG_ERROR(u"FindObject: %x belongs to cache %x, not %x", (UINT64)Object, (UINT64)FoundSlab->Cache, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((UINT64)Object < SlabAddress + sizeof(SYSTEM_SLAB))
    {
        LOG_ERROR(u"FindObject: %x points into the header of slab %x", (UINT64)Object, SlabAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ObjectOffset = (UINT64)Object - SlabAddress - sizeof(SYSTEM_SLAB);
    if ((0 != (ObjectOffset % Cache->ObjectSize)) || ((ObjectOffset / Cache->ObjectSize) >= Cache->ObjectsPerSlab))
    {
        LOG_ERROR(u"FindObject: %x is not the start of an object of cache %x", (UINT64)Object, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ObjectIndex = ObjectOffset / Cache->ObjectSize;
    if (0 != (FoundSlab->FreeBitmap[ObjectIndex / 64] & (1ULL << (ObjectIndex % 64))))
    {
        LOG_ERROR(u"FindObject: %x of cache %x is already free", (UINT64)Object, (UINT64)Cache);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Slab = FoundSlab;
    *Index = ObjectIndex;

Cleanup:
    return Status;
}

static STATUS API SystemSlabAllocateObject(IN SYSTEM_SLAB_CACHE *Cache, OUT VOID **Object)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    SYSTEM_SLAB_SOURCE SlabSource = SystemSlabSourceNew;
    VOID *NewObject = NULL_PTR;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"AllocateObject: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"AllocateObject: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"AllocateObject: object output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Object)
    {
        LOG_ERROR(u"AllocateObject: object output is not NULL on entry: %x", (UINT64)*Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Cache->Partial)
    {
        Slab = Cache->Partial;
        SlabSource = SystemSlabSourcePartial;
    }
    else if (NULL_PTR != Cache->Empty)
    {
        Slab = Cache->Empty;
        SlabSource = SystemSlabSourceEmpty;
    }
    else
    {
        Status = SystemSlabGrow(Cache, &Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
        SlabSource = SystemSlabSourceNew;
    }

    Status = SystemSlabTakeObject(Cache, Slab, &NewObject);
    if (E_OK != Status)
    {
        if (SystemSlabSourceNew == SlabSource)
        {
            (VOID) SystemSlabShrink(Cache, &Slab);
        }
        goto Cleanup;
    }

    if ((SystemSlabSourcePartial == SlabSource) && (0 == Slab->FreeCount))
    {
        Status = SystemSlabListRemove(&Cache->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        Status = SystemSlabListInsert(&Cache->Full, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else if (SystemSlabSourceEmpty == SlabSource)
    {
        Status = SystemSlabListRemove(&Cache->Empty, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        Status = SystemSlabListInsert(&Cache->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else if (SystemSlabSourceNew == SlabSource)
    {
        Status = SystemSlabListInsert(&Cache->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

    Cache->InUse = Cache->InUse + 1;
    *Object = NewObject;

Cleanup:
    return Status;
}

static STATUS API SystemSlabFreeObject(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Object)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    UINT64 Index = 0;
    BOOLEAN WasFull = FALSE;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"FreeObject: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Cache->ObjectSize)
    {
        LOG_ERROR(u"FreeObject: cache %x is not created", (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"FreeObject: object pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Object)
    {
        LOG_ERROR(u"FreeObject: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindObject(Cache, *Object, &Slab, &Index);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    WasFull = (0 == Slab->FreeCount);
    Slab->FreeBitmap[Index / 64] |= (1ULL << (Index % 64));
    Slab->FreeCount = Slab->FreeCount + 1;
    Cache->InUse = Cache->InUse - 1;
    *Object = NULL_PTR;

    if (TRUE == WasFull)
    {
        Status = SystemSlabListRemove(&Cache->Full, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        Status = SystemSlabListInsert(&Cache->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else if (Slab->FreeCount == Cache->ObjectsPerSlab)
    {
        Status = SystemSlabListRemove(&Cache->Partial, Slab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        if (NULL_PTR == Cache->Empty)
        {
            Status = SystemSlabListInsert(&Cache->Empty, Slab);
            if (E_OK != Status)
            {
                goto Cleanup;
            }
        }
        else
        {
            Status = SystemSlabShrink(Cache, &Slab);
            if (E_OK != Status)
            {
                (VOID) SystemSlabListInsert(&Cache->Partial, Slab);
                goto Cleanup;
            }
        }
    }

Cleanup:
    return Status;
}
