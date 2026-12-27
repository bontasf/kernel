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

#ifndef _SYSTEM_HEAP_H_
#define _SYSTEM_HEAP_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "system_slab.h"
#include "system_virtual_range.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_HEAP SYSTEM_HEAP;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemHeapInit(VOID);

STATUS API SystemHeapAllocate(OUT VOID **Buffer, IN UINT64 Size);

STATUS API SystemHeapFree(IN OUT VOID **Buffer);

STATUS API SystemHeapCreate(OUT SYSTEM_HEAP **Heap, IN SYSTEM_SLAB_ARENA *Arena, IN SYSTEM_VIRTUAL_RANGE_REGION *Region);

STATUS API SystemHeapDestroy(IN OUT SYSTEM_HEAP **Heap);

STATUS API SystemHeapAllocateFrom(IN SYSTEM_HEAP *Heap, OUT VOID **Buffer, IN UINT64 Size);

STATUS API SystemHeapFreeTo(IN SYSTEM_HEAP *Heap, IN OUT VOID **Buffer);

#endif /* _SYSTEM_HEAP_H_ */
