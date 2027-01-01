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
#include "system_memory_types.h"
#include "system_physical_memory.h"
#include "system_virtual_memory.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_SLAB"

#define SYSTEM_SLAB_RECORD_SIZE                 (64ULL)
#define SYSTEM_SLAB_OBJECT_ALIGNMENT            (16ULL)
#define SYSTEM_SLAB_LARGEST_OBJECT_SIZE         (2048ULL)
#define SYSTEM_SLAB_BITMAP_WORDS                (4ULL)
#define SYSTEM_SLAB_RECORDS_PER_TABLE_PAGE      (SYSTEM_MEMORY_PAGE_SIZE / SYSTEM_SLAB_RECORD_SIZE)

/* A slot is the slab's page and one page that is never mapped */
#define SYSTEM_SLAB_SLOT_PAGES                  (2ULL)
#define SYSTEM_SLAB_SLOT_SIZE                   (SYSTEM_SLAB_SLOT_PAGES * SYSTEM_MEMORY_PAGE_SIZE)

/* The kernel's slab region is root entry 320 of the address space */
#define SYSTEM_SLAB_REGION_BASE                 (0xFFFFA00000000000ULL)
#define SYSTEM_SLAB_REGION_SIZE                 (1ULL << 39)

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

COMPILE_ASSERT(sizeof(SYSTEM_SLAB) == SYSTEM_SLAB_RECORD_SIZE, SYSTEM_SLAB_RECORD_IS_64_BYTES);

COMPILE_ASSERT((SYSTEM_MEMORY_PAGE_SIZE % SYSTEM_SLAB_RECORD_SIZE) == 0, SYSTEM_SLAB_TABLE_PAGE_HOLDS_WHOLE_RECORDS);

COMPILE_ASSERT((SYSTEM_MEMORY_PAGE_SIZE / SYSTEM_SLAB_OBJECT_ALIGNMENT) <= (SYSTEM_SLAB_BITMAP_WORDS * 64ULL), SYSTEM_SLAB_BITMAP_HOLDS_EVERY_OBJECT);

typedef struct _SYSTEM_SLAB_ARENA
{
    SYSTEM_SLAB *Records;
    VIRTUAL_ADDRESS FirstSlotAddress;
    VIRTUAL_ADDRESS EndAddress;
    UINT64 SlotCapacity;
    UINT64 SlotsEverUsed;
    UINT64 TablePagesMapped;
    SYSTEM_SLAB *ReleasedSlots;
    SYSTEM_SLAB_CACHE *Caches;
} SYSTEM_SLAB_ARENA;

typedef struct _SYSTEM_SLAB_CACHE
{
    CHAR16 Tag[SYSTEM_SLAB_TAG_LENGTH];
    UINT32 ObjectSize;
    UINT16 ObjectsPerSlab;
    UINT16 Reserved0;
    UINT64 LockReserved;
    SYSTEM_SLAB_ARENA *Arena;
    SYSTEM_SLAB *Partial;
    SYSTEM_SLAB *Full;
    SYSTEM_SLAB *Empty;
    UINT64 InUse;
    UINT64 SlabCount;
    SYSTEM_SLAB_CACHE *NextInArena;
} SYSTEM_SLAB_CACHE;

COMPILE_ASSERT((sizeof(SYSTEM_SLAB_ARENA) % SYSTEM_SLAB_OBJECT_ALIGNMENT) == 0, SYSTEM_SLAB_ARENA_RECORD_IS_ALIGNED);

COMPILE_ASSERT((sizeof(SYSTEM_SLAB_CACHE) % SYSTEM_SLAB_OBJECT_ALIGNMENT) == 0, SYSTEM_SLAB_CACHE_RECORD_IS_ALIGNED);

COMPILE_ASSERT((SYSTEM_MEMORY_PAGE_SIZE / SYSTEM_SLAB_LARGEST_OBJECT_SIZE) >= 2, SYSTEM_SLAB_HOLDS_TWO_OBJECTS);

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

static SYSTEM_SLAB_ARENA SystemSlabKernelArena;

static SYSTEM_SLAB_CACHE *SystemSlabArenaCache = NULL_PTR;

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemSlabKernelSpace = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemSlabCheckArena(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_SLAB_ARENA *Arena);

static STATUS API SystemSlabCheckCache(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_SLAB_CACHE *Cache);

static STATUS API SystemSlabLayOutArena(OUT SYSTEM_SLAB_ARENA *Arena, IN VIRTUAL_ADDRESS BaseAddress, IN UINT64 PageCount);

static STATUS API SystemSlabReleasePage(IN VIRTUAL_ADDRESS PageAddress);

static STATUS API SystemSlabGetSlabAddress(IN CONST SYSTEM_SLAB_ARENA *Arena, IN CONST SYSTEM_SLAB *Slab, OUT VIRTUAL_ADDRESS *SlabAddress);

static STATUS API SystemSlabFindSlab(IN CONST SYSTEM_SLAB_ARENA *Arena, IN VIRTUAL_ADDRESS Address, OUT SYSTEM_SLAB **Slab);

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

    if (0 != SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryGetKernelSpace(&SystemSlabKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabLayOutArena(&SystemSlabKernelArena, SYSTEM_SLAB_REGION_BASE, SYSTEM_SLAB_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE);
    if (E_OK != Status)
    {
        SystemSlabKernelSpace = NULL_PTR;
        goto Cleanup;
    }

    MemorySet(&SystemSlabCacheOfCaches, 0, sizeof(SystemSlabCacheOfCaches));
    MemoryCopy(SystemSlabCacheOfCaches.Tag, u"SLAB", SYSTEM_SLAB_TAG_LENGTH * sizeof(*SystemSlabCacheOfCaches.Tag));
    SystemSlabCacheOfCaches.Arena = &SystemSlabKernelArena;
    SystemSlabCacheOfCaches.ObjectsPerSlab = SYSTEM_MEMORY_PAGE_SIZE / sizeof(SYSTEM_SLAB_CACHE);
    SystemSlabCacheOfCaches.ObjectSize = sizeof(SYSTEM_SLAB_CACHE);

    Status = SystemSlabCacheCreate(&SystemSlabArenaCache, &SystemSlabKernelArena, u"AREN", sizeof(SYSTEM_SLAB_ARENA));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the arena cache failed with status %x", Status);
        SystemSlabCacheOfCaches.ObjectSize = 0;
        SystemSlabKernelSpace = NULL_PTR;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemSlabGetKernelArena(OUT SYSTEM_SLAB_ARENA **Arena)
{
    STATUS Status = E_OK;

    if (0 == SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"GetKernelArena: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"GetKernelArena: arena output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Arena)
    {
        LOG_ERROR(u"GetKernelArena: arena output is not NULL on entry: %x", (UINT64)*Arena);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Arena = &SystemSlabKernelArena;

Cleanup:
    return Status;
}

STATUS API SystemSlabArenaCreate(OUT SYSTEM_SLAB_ARENA **Arena, IN VIRTUAL_ADDRESS BaseAddress, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA NewArena;

    if (0 == SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"ArenaCreate: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"ArenaCreate: arena output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Arena)
    {
        LOG_ERROR(u"ArenaCreate: arena output is not NULL on entry: %x", (UINT64)*Arena);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabLayOutArena(&NewArena, BaseAddress, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemSlabAllocateObject(SystemSlabArenaCache, (VOID **)Arena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ArenaCreate: allocating the arena record failed with status %x", Status);
        goto Cleanup;
    }

    MemoryCopy(*Arena, &NewArena, sizeof(NewArena));

Cleanup:
    return Status;
}

STATUS API SystemSlabArenaDestroy(IN OUT SYSTEM_SLAB_ARENA **Arena)
{
    STATUS Status = E_OK;
    STATUS SlotFreeStatus = E_OK;
    STATUS TablePageFreeStatus = E_OK;
    SYSTEM_SLAB_CACHE *Cache = NULL_PTR;

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"ArenaDestroy: arena pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Arena)
    {
        LOG_ERROR(u"ArenaDestroy: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckArena(u"ArenaDestroy", *Arena);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (&SystemSlabKernelArena == *Arena)
    {
        LOG_ERROR(u"ArenaDestroy: the kernel's arena is never destroyed");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    while ((NULL_PTR != (*Arena)->Caches) && (E_OK == Status))
    {
        Cache = (*Arena)->Caches;
        (*Arena)->Caches = (*Arena)->Caches->NextInArena;
        Cache->ObjectSize = 0;
        Status = SystemSlabFreeObject(&SystemSlabCacheOfCaches, (VOID **)&Cache);
    }
    if (E_OK != Status)
    {
        LOG_ERROR(u"ArenaDestroy: freeing a cache record failed with status %x", Status);
        goto Cleanup;
    }

    for (UINT64 SlotIndex = 0; SlotIndex < (*Arena)->SlotsEverUsed; SlotIndex ++)
    {
        SlotFreeStatus = SystemSlabReleasePage((*Arena)->FirstSlotAddress + (SlotIndex * SYSTEM_SLAB_SLOT_SIZE));
        if (E_OK != SlotFreeStatus)
        {
            Status = E_NOT_OK;
        }
    }

    for (UINT64 TablePageIndex = 0; TablePageIndex < (*Arena)->TablePagesMapped; TablePageIndex ++)
    {
        TablePageFreeStatus = SystemSlabReleasePage((VIRTUAL_ADDRESS)(*Arena)->Records + (TablePageIndex * SYSTEM_MEMORY_PAGE_SIZE));
        if (E_OK != TablePageFreeStatus)
        {
            Status = E_NOT_OK;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"ArenaDestroy: arena %x still holds pages, it stays", (UINT64)*Arena);
        goto Cleanup;
    }

    Status = SystemSlabFreeObject(SystemSlabArenaCache, (VOID **)Arena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ArenaDestroy: freeing the arena record failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemSlabCacheCreate
(
    OUT SYSTEM_SLAB_CACHE **Cache,
    IN SYSTEM_SLAB_ARENA *Arena,
    IN CONST CHAR16 *Tag,
    IN UINT32 ObjectSize
)
{
    STATUS Status = E_OK;
    UINT64 RoundedSize = 0;
    SYSTEM_SLAB_CACHE *NewCache = NULL_PTR;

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

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"CacheCreate: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckArena(u"CacheCreate", Arena);
    if (E_OK != Status)
    {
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

    RoundedSize = (ObjectSize + 0xFULL) & ~0xFULL;
    Status = SystemSlabAllocateObject(&SystemSlabCacheOfCaches, (VOID **)&NewCache);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    MemoryCopy(NewCache->Tag, Tag, SYSTEM_SLAB_TAG_LENGTH * sizeof(*NewCache->Tag));
    NewCache->Arena = Arena;
    NewCache->ObjectsPerSlab = SYSTEM_MEMORY_PAGE_SIZE / RoundedSize;
    NewCache->InUse = 0;
    NewCache->ObjectSize = RoundedSize;

    *Cache = NewCache;
    NewCache->NextInArena = Arena->Caches;
    Arena->Caches = NewCache;

Cleanup:
    return Status;
}

STATUS API SystemSlabCacheDestroy(IN OUT SYSTEM_SLAB_CACHE **Cache)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;
    UINT64 OldSize = 0;
    SYSTEM_SLAB_CACHE **Link = NULL_PTR;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"CacheDestroy: cache pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Cache)
    {
        LOG_ERROR(u"CacheDestroy: cache is NULL");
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
            if (NULL_PTR != Slab)
            {
                (VOID) SystemSlabListInsert(&(*Cache)->Partial, Slab);
            }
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
            if (NULL_PTR != Slab)
            {
                (VOID) SystemSlabListInsert(&(*Cache)->Empty, Slab);
            }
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

    Link = &(*Cache)->Arena->Caches;
    while ((NULL_PTR != *Link) && (*Cache != *Link))
    {
        Link = &(*Link)->NextInArena;
    }

    if (NULL_PTR == (*Link))
    {
        LOG_ERROR(u"CacheDestroy: cache %x is not on the list of its arena", (UINT64)*Cache);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *Link = (*Cache)->NextInArena;
    OldSize = (*Cache)->ObjectSize;
    (*Cache)->ObjectSize = 0;
    Status = SystemSlabFreeObject(&SystemSlabCacheOfCaches, (VOID **)Cache);
    if (E_OK != Status)
    {
        if (NULL_PTR != *Cache)
        {
            *Link = *Cache;
            (*Cache)->ObjectSize = OldSize;
        }
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemSlabAllocate(IN SYSTEM_SLAB_CACHE *Cache, OUT VOID **Object)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"Allocate: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"CheckObject: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"Free: cache is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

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

STATUS API SystemSlabFindCache(IN SYSTEM_SLAB_ARENA *Arena, IN CONST VOID *Object, OUT SYSTEM_SLAB_CACHE **Cache)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB *Slab = NULL_PTR;

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"FindCache: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckArena(u"FindCache", Arena);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"FindCache: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Cache)
    {
        LOG_ERROR(u"FindCache: cache output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Cache)
    {
        LOG_ERROR(u"FindCache: cache output is not NULL on entry: %x", (UINT64)*Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabFindSlab(Arena, (VIRTUAL_ADDRESS)Object, &Slab);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (Slab->Cache != &SystemSlabCacheOfCaches)
    {
        Status = SystemSlabCheckCache(u"FindCache", Slab->Cache);
        if (E_OK != Status)
        {
            LOG_ERROR(u"FindCache: the slab of %x names cache %x, which is not live", (UINT64)Object, (UINT64)Slab->Cache);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    if (Slab->Cache->Arena != Arena)
    {
        LOG_ERROR(u"FindCache: the slab of %x names cache %x, which lives in another arena", (UINT64)Object, (UINT64)Slab->Cache);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *Cache = Slab->Cache;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemSlabCheckArena(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_SLAB_ARENA *Arena)
{
    STATUS Status = E_OK;
    BOOLEAN IsKernelArena = FALSE;
    SYSTEM_SLAB *FoundSlab = NULL_PTR;
    UINT64 FoundIndex = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckArena: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemSlabCacheOfCaches.ObjectSize)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"%s: arena is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    IsKernelArena = (Arena == &SystemSlabKernelArena);
    if (FALSE == IsKernelArena)
    {
        Status = SystemSlabFindObject(SystemSlabArenaCache, Arena, &FoundSlab, &FoundIndex);
        if (E_OK != Status)
        {
            LOG_ERROR(u"%s: %x is not a live arena", FunctionName, (UINT64)Arena);
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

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

static STATUS API SystemSlabLayOutArena(OUT SYSTEM_SLAB_ARENA *Arena, IN VIRTUAL_ADDRESS BaseAddress, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 ByteCount = 0;
    UINT64 TableBytes = 0;

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"LayOutArena: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((BaseAddress < SYSTEM_MEMORY_HIGHER_HALF_START) || (0 != (BaseAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"LayOutArena: base %x is not a page of the higher half", BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageCount > ((0xFFFFFFFFFFFFFFFFULL - BaseAddress) / SYSTEM_MEMORY_PAGE_SIZE))
    {
        LOG_ERROR(u"LayOutArena: %u pages from %x run past the end of the address space", PageCount, BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ByteCount = PageCount * SYSTEM_MEMORY_PAGE_SIZE;
    if (ByteCount < (2ULL * SYSTEM_MEMORY_PAGE_SIZE) + SYSTEM_SLAB_SLOT_SIZE + SYSTEM_SLAB_RECORD_SIZE)
    {
        LOG_ERROR(u"LayOutArena: %u pages are too few for one slab", PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(Arena, 0, sizeof(*Arena));
    Arena->SlotCapacity = (ByteCount - (2ULL * SYSTEM_MEMORY_PAGE_SIZE)) / (SYSTEM_SLAB_SLOT_SIZE + SYSTEM_SLAB_RECORD_SIZE);
    TableBytes = (((Arena->SlotCapacity * SYSTEM_SLAB_RECORD_SIZE) + SYSTEM_MEMORY_PAGE_SIZE - 1) / SYSTEM_MEMORY_PAGE_SIZE) * SYSTEM_MEMORY_PAGE_SIZE;
    Arena->Records = (SYSTEM_SLAB *)BaseAddress;
    Arena->FirstSlotAddress = BaseAddress + TableBytes + SYSTEM_MEMORY_PAGE_SIZE;
    Arena->EndAddress = BaseAddress + ByteCount;

Cleanup:
    return Status;
}

static STATUS API SystemSlabReleasePage(IN VIRTUAL_ADDRESS PageAddress)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS FramePhysicalAddress = 0;
    UINT64 FramePageCount = 0;

    if ((0 == PageAddress) || (0 != (PageAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"ReleasePage: address %x is 0 or not page aligned", PageAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryQuery(SystemSlabKernelSpace, PageAddress, &FramePhysicalAddress, NULL_PTR, NULL_PTR);
    if (E_NOT_FOUND == Status)
    {
        Status = E_OK;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"ReleasePage: reading the page at %x failed with status %x", PageAddress, Status);
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryGetBlockPageCount(FramePhysicalAddress, &FramePageCount);
    if ((E_OK != Status) || (1 != FramePageCount))
    {
        LOG_ERROR(u"ReleasePage: frame %x at %x is not one allocated frame, status %x, pages %u", FramePhysicalAddress, PageAddress, Status, FramePageCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryUnmapPages(SystemSlabKernelSpace, PageAddress, 1);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReleasePage: unmapping %x failed with status %x", PageAddress, Status);
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryFreePages(&FramePhysicalAddress);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReleasePage: freeing the frame of %x failed with status %x", PageAddress, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemSlabGetSlabAddress(IN CONST SYSTEM_SLAB_ARENA *Arena, IN CONST SYSTEM_SLAB *Slab, OUT VIRTUAL_ADDRESS *SlabAddress)
{
    STATUS Status = E_OK;
    UINT64 Offset = 0;
    UINT64 Index = 0;

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"GetSlabAddress: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"GetSlabAddress: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SlabAddress)
    {
        LOG_ERROR(u"GetSlabAddress: slab address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *SlabAddress)
    {
        LOG_ERROR(u"GetSlabAddress: slab address output is not 0 on entry: %x", *SlabAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((UINT64)Slab < (UINT64)Arena->Records)
    {
        LOG_ERROR(u"GetSlabAddress: %x lies before the record table %x", (UINT64)Slab, (UINT64)Arena->Records);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Offset = (UINT64)Slab - (UINT64)Arena->Records;
    Index = Offset / sizeof(*Arena->Records);

    if ((0 != (Offset % sizeof(*Arena->Records))) || (Index >= Arena->SlotsEverUsed))
    {
        LOG_ERROR(u"GetSlabAddress: %x is not the record of a used slot", (UINT64)Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *SlabAddress = Arena->FirstSlotAddress + (Index * SYSTEM_SLAB_SLOT_SIZE);

Cleanup:
    return Status;
}

static STATUS API SystemSlabFindSlab(IN CONST SYSTEM_SLAB_ARENA *Arena, IN VIRTUAL_ADDRESS Address, OUT SYSTEM_SLAB **Slab)
{
    STATUS Status = E_OK;
    UINT64 Index = 0;

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"FindSlab: arena is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"FindSlab: slab output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Slab)
    {
        LOG_ERROR(u"FindSlab: slab output is not NULL on entry: %x", (UINT64)*Slab);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Address < (VIRTUAL_ADDRESS)Arena->Records) || (Address >= Arena->EndAddress))
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (Address < (Arena->FirstSlotAddress - SYSTEM_MEMORY_PAGE_SIZE))
    {
        LOG_ERROR(u"FindSlab: %x lies in the record table, not in a slab", Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Address < Arena->FirstSlotAddress)
    {
        LOG_ERROR(u"FindSlab: %x lies in the unmapped page between the record table and the first slot", Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Index = (Address - Arena->FirstSlotAddress) / SYSTEM_SLAB_SLOT_SIZE;
    if (Index >= Arena->SlotsEverUsed)
    {
        LOG_ERROR(u"FindSlab: %x lies in slot %u, which never held a slab", Address, Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (((Address - Arena->FirstSlotAddress) % SYSTEM_SLAB_SLOT_SIZE) >= SYSTEM_MEMORY_PAGE_SIZE)
    {
        LOG_ERROR(u"FindSlab: %x lies in the unmapped part of slot %u", Address, Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Arena->Records[Index].Cache)
    {
        LOG_ERROR(u"FindSlab: %x lies in slot %u, which holds no slab now", Address, Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Slab = &Arena->Records[Index];

Cleanup:
    return Status;
}

static STATUS API SystemSlabGrow(IN SYSTEM_SLAB_CACHE *Cache, OUT SYSTEM_SLAB **Slab)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;
    SYSTEM_SLAB *NewSlab = NULL_PTR;
    UINT64 SlotIndex = 0;
    BOOLEAN IsReleasedSlot = FALSE;
    PHYSICAL_ADDRESS TableFrame = 0;
    VIRTUAL_ADDRESS SlabAddress = 0;
    PHYSICAL_ADDRESS SlabFrame = 0;
    UINT64 RemainingObjectPerSlab = 0;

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

    if (NULL_PTR == Cache->Arena)
    {
        LOG_ERROR(u"Grow: cache %x has no arena", (UINT64)Cache);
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

    Arena = Cache->Arena;
    if (NULL_PTR != Arena->ReleasedSlots)
    {
        NewSlab = Arena->ReleasedSlots;
        if (NULL_PTR != NewSlab->Cache)
        {
            LOG_ERROR(u"Grow: released slot %x still names cache %x", (UINT64)NewSlab, (UINT64)NewSlab->Cache);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        SlotIndex = ((UINT64)NewSlab - (UINT64)Arena->Records) / SYSTEM_SLAB_RECORD_SIZE;
        IsReleasedSlot = TRUE;
    }
    else
    {
        if (Arena->SlotsEverUsed >= Arena->SlotCapacity)
        {
            LOG_ERROR(u"Grow: all %u slots of the arena hold a slab", Arena->SlotCapacity);
            Status = E_OUT_OF_MEMORY;
            goto Cleanup;
        }

        SlotIndex = Arena->SlotsEverUsed;
        if ((SlotIndex / SYSTEM_SLAB_RECORDS_PER_TABLE_PAGE) >= Arena->TablePagesMapped)
        {
            Status = SystemPhysicalMemoryAllocatePages(&TableFrame, 1);
            if (E_OK != Status)
            {
                goto Cleanup;
            }

            Status = SystemVirtualMemoryMapPages
            (
                SystemSlabKernelSpace,
                (UINT64)Arena->Records + (Arena->TablePagesMapped * SYSTEM_MEMORY_PAGE_SIZE),
                TableFrame,
                1,
                SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
                MemoryCacheWriteBack
            );
            if (E_OK != Status)
            {
                LOG_ERROR(u"Grow: mapping a record table page for slot %u failed with status %x", SlotIndex, Status);
                (VOID) SystemPhysicalMemoryFreePages(&TableFrame);
                if (E_OUT_OF_MEMORY != Status)
                {
                    Status = E_NOT_OK;
                }
                goto Cleanup;
            }

            Arena->TablePagesMapped = Arena->TablePagesMapped + 1;
        }

        NewSlab = &Arena->Records[SlotIndex];
    }

    SlabAddress = Arena->FirstSlotAddress + (SlotIndex * SYSTEM_SLAB_SLOT_SIZE);
    Status = SystemPhysicalMemoryAllocatePages(&SlabFrame, 1);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryMapPages
    (
        SystemSlabKernelSpace,
        SlabAddress,
        SlabFrame,
        1,
        SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
        MemoryCacheWriteBack
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Grow: mapping the slab page at %x failed with status %x", SlabAddress, Status);
        (VOID) SystemPhysicalMemoryFreePages(&SlabFrame);
        if (E_OUT_OF_MEMORY != Status)
        {
            Status = E_NOT_OK;
        }
        goto Cleanup;
    }

    if (TRUE == IsReleasedSlot)
    {
        Arena->ReleasedSlots = NewSlab->Next;
    }
    else
    {
        Arena->SlotsEverUsed = Arena->SlotsEverUsed + 1;
    }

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
    NewSlab->Cache = Cache;
    Cache->SlabCount = Cache->SlabCount + 1;

    *Slab = NewSlab;

Cleanup:
    return Status;
}

static STATUS API SystemSlabShrink(IN SYSTEM_SLAB_CACHE *Cache, IN OUT SYSTEM_SLAB **Slab)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;
    VIRTUAL_ADDRESS SlabAddress = 0;
    STATUS FrameStatus = E_OK;
    PHYSICAL_ADDRESS SlabFrame = 0;
    UINT64 PageCount = 0;
    BOOLEAN IsPageGone = FALSE;
    BOOLEAN IsFrameGivenBack = FALSE;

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

    if (NULL_PTR == Cache->Arena)
    {
        LOG_ERROR(u"Shrink: cache %x has no arena", (UINT64)Cache);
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

    Arena = Cache->Arena;
    Status = SystemSlabGetSlabAddress(Arena, *Slab, &SlabAddress);
    if (E_OK != Status)
    {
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

    FrameStatus = SystemVirtualMemoryQuery(SystemSlabKernelSpace, SlabAddress, &SlabFrame, NULL_PTR, NULL_PTR);
    if (E_OK == FrameStatus)
    {
        FrameStatus = SystemPhysicalMemoryGetBlockPageCount(SlabFrame, &PageCount);
        if ((E_OK != FrameStatus) || (1 != PageCount))
        {
            LOG_ERROR(u"Shrink: frame %x of slab %x is not one allocated frame, status %x, pages %u", SlabFrame, (UINT64)*Slab, FrameStatus, PageCount);
        }

        Status = SystemVirtualMemoryUnmapPages(SystemSlabKernelSpace, SlabAddress, 1);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Shrink: unmapping %x failed with status %x, the slab stays", SlabAddress, Status);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        IsPageGone = TRUE;
        if (1 == PageCount)
        {
            FrameStatus = SystemPhysicalMemoryFreePages(&SlabFrame);
            if (E_OK == FrameStatus)
            {
                IsFrameGivenBack = TRUE;
            }
            else
            {
                LOG_ERROR(u"Shrink: freeing frame %x of slab %x failed with status %x", SlabFrame, (UINT64)*Slab, FrameStatus);
            }
        }
    }
    else if (E_NOT_FOUND == FrameStatus)
    {
        LOG_ERROR(u"Shrink: no page is mapped at %x for slab %x", SlabAddress, (UINT64)*Slab);
        IsPageGone = TRUE;
    }
    else
    {
        LOG_ERROR(u"Shrink: reading the page at %x of slab %x failed with status %x, its slot is not used again", SlabAddress, (UINT64)*Slab, FrameStatus);
    }

    (*Slab)->Cache = NULL_PTR;
    (*Slab)->Previous = NULL_PTR;

    if (TRUE == IsPageGone)
    {
        (*Slab)->Next = Arena->ReleasedSlots;
        Arena->ReleasedSlots = *Slab;
    }

    if (FALSE == IsFrameGivenBack)
    {
        LOG_ERROR(u"Shrink: slab %x is given up without giving a frame back", (UINT64)*Slab);
        Status = E_NOT_OK;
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
    VIRTUAL_ADDRESS SlabAddress = 0;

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

    for (UINT8 FreeBitmapIndex = 0; (FreeBitmapIndex < SYSTEM_SLAB_BITMAP_WORDS) && (FALSE == FoundFreeSlot); FreeBitmapIndex ++)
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

    Status = SystemSlabGetSlabAddress(Cache->Arena, Slab, &SlabAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    ObjectAddress = SlabAddress + (FoundIndex * Cache->ObjectSize);
    Slab->FreeBitmap[FoundBitmapIndex] = Slab->FreeBitmap[FoundBitmapIndex] & ~(1ULL << FoundBitIndex);
    Slab->FreeCount = Slab->FreeCount - 1;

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
    VIRTUAL_ADDRESS SlabAddress = 0;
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

    Status = SystemSlabFindSlab(Cache->Arena, (VIRTUAL_ADDRESS)Object, &FoundSlab);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FindObject: %x is not in a slab of cache %x, slab lookup status %x", (UINT64)Object, (UINT64)Cache, Status);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (FoundSlab->Cache != Cache)
    {
        LOG_ERROR(u"FindObject: %x belongs to cache %x, not %x", (UINT64)Object, (UINT64)FoundSlab->Cache, (UINT64)Cache);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabGetSlabAddress(Cache->Arena, FoundSlab, &SlabAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    ObjectOffset = (UINT64)Object - SlabAddress;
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
    Slab->FreeBitmap[Index / 64] |= 1ULL << (Index % 64);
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
                if (NULL_PTR != Slab)
                {
                    (VOID) SystemSlabListInsert(&Cache->Partial, Slab);
                }
                goto Cleanup;
            }
        }
    }

Cleanup:
    return Status;
}
