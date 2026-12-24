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

#ifndef _SYSTEM_PAGING_H_
#define _SYSTEM_PAGING_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "system_memory_types.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

/* SystemPagingMapPages flags */
#define SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE        (1ULL << 0)
#define SYSTEM_PAGING_MEMORY_FLAG_EXECUTE           (1ULL << 1)
#define SYSTEM_PAGING_MEMORY_FLAG_USER_MODE         (1ULL << 2)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef STATUS API (*SYSTEM_PAGING_ALLOCATE_PAGES)(OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount);
typedef STATUS API (*SYSTEM_PAGING_FREE_PAGES)(IN OUT PHYSICAL_ADDRESS *PhysicalAddress);
typedef VIRTUAL_ADDRESS API (*SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL)(IN CONST PHYSICAL_ADDRESS PhysicalAddress);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPagingInitProcessor(VOID);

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
);

STATUS API SystemPagingUnmapPages
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingQuery
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingUpdateFlags
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingFillKernelHalf
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_ALLOCATE_PAGES AllocatePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingSetRootEntriesNoExecute
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN UINT64 FirstRootEntry,
    IN UINT64 RootEntryCount,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingDestroyLowerHalf
(
    IN PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

#endif /* _SYSTEM_PAGING_H_ */
