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

#ifndef _SYSTEM_VIRTUAL_MEMORY_H_
#define _SYSTEM_VIRTUAL_MEMORY_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "system_memory_types.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

/* SystemVirtualMemoryMapPages flags */
#define SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE        (1ULL << 0)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_EXECUTE           (1ULL << 2)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_GLOBAL_ENABLED    (1ULL << 3)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_USER_MODE         (1ULL << 4)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_VIRTUAL_MEMORY_SPACE SYSTEM_VIRTUAL_MEMORY_SPACE;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

STATUS API SystemVirtualMemoryGetKernelSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **KernelSpace);

STATUS API SystemVirtualMemoryCreateSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace);

STATUS API SystemVirtualMemoryCreateSpaceBelow4GiB(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace);

STATUS API SystemVirtualMemoryDestroySpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace);

STATUS API SystemVirtualMemorySwitchSpace(IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace);

STATUS API SystemVirtualMemoryGetPageMapLevel4PhysicalAddress
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    OUT PHYSICAL_ADDRESS *PageMapLevel4PhysicalAddress
);

STATUS API SystemVirtualMemoryMapPages
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN MEMORY_CACHE_TYPE MemoryCacheType
);

STATUS API SystemVirtualMemoryUnmapPages
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount
);

STATUS API SystemVirtualMemoryUpdateFlags
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags
);

STATUS API SystemVirtualMemoryQuery
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType
);

#endif /* _SYSTEM_VIRTUAL_MEMORY_H_ */
