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

#ifndef _SYSTEM_SLAB_H_
#define _SYSTEM_SLAB_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define SYSTEM_SLAB_TAG_LENGTH (4)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_SLAB_ARENA SYSTEM_SLAB_ARENA;

typedef struct _SYSTEM_SLAB_CACHE SYSTEM_SLAB_CACHE;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemSlabInit(VOID);

STATUS API SystemSlabGetKernelArena(OUT SYSTEM_SLAB_ARENA **Arena);

STATUS API SystemSlabArenaCreate(OUT SYSTEM_SLAB_ARENA **Arena, IN VIRTUAL_ADDRESS BaseAddress, IN UINT64 PageCount);

STATUS API SystemSlabArenaDestroy(IN OUT SYSTEM_SLAB_ARENA **Arena);

STATUS API SystemSlabCacheCreate
(
    OUT SYSTEM_SLAB_CACHE **Cache,
    IN SYSTEM_SLAB_ARENA *Arena,
    IN CONST CHAR16 *Tag,
    IN UINT32 ObjectSize
);

STATUS API SystemSlabCacheDestroy(IN OUT SYSTEM_SLAB_CACHE **Cache);

STATUS API SystemSlabAllocate(IN SYSTEM_SLAB_CACHE *Cache, OUT VOID **Object);

STATUS API SystemSlabCheckObject(IN SYSTEM_SLAB_CACHE *Cache, IN CONST VOID *Object);

STATUS API SystemSlabFree(IN SYSTEM_SLAB_CACHE *Cache, IN OUT VOID **Object);

STATUS API SystemSlabFindCache(IN SYSTEM_SLAB_ARENA *Arena, IN CONST VOID *Object, OUT SYSTEM_SLAB_CACHE **Cache);

#endif /* _SYSTEM_SLAB_H_ */
