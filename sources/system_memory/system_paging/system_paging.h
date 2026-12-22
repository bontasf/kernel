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

#include "platform_types.h"
#include "system_memory_types.h"

#define PAGE_ATTRIBUTE_DECODING_TABLE_MSR       0x277
#define EXTENDED_FEATURE_ENABLE_REGISTER_MSR    0xC0000080

#define MSR_ENABLE_NO_EXECUTE_FLAG  (1ULL << 11)

#define PRESENT_MASK            (1ULL << 0ULL)
#define READ_WRITE_MASK         (1ULL << 1ULL)
#define USER_SUPERVISOR_MASK    (1ULL << 2ULL)
#define GLOBAL_ENABLE_MASK      (1ULL << 8ULL)
#define EXECUTE_DISABLE_MASK    (1ULL << 63ULL)

#define SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE        (1ULL << 0)
#define SYSTEM_PAGING_MEMORY_FLAG_EXEC              (1ULL << 2)
#define SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED    (1ULL << 3)
#define SYSTEM_PAGING_MEMORY_USERMODE               (1ULL << 4)

typedef enum PAGE_LEVEL
{
    VirtualMemoryPageLevelPageMapLevel4,
    VirtualMemoryPageLevelPageDirectoryPointerTable,
    VirtualMemoryPageLevelPageDirectory,
    VirtualMemoryPageLevelPageTable,
    VirtualMemoryPageLevelInvalid
} PAGE_LEVEL;

typedef STATUS API (*SYSTEM_PAGING_ALLOCATE_PAGES)(OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount);
typedef STATUS API (*SYSTEM_PAGING_FREE_PAGES)(IN OUT UINT64 *PhysicalAddress);
typedef VIRTUAL_ADDRESS API (*SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL)(IN CONST PHYSICAL_ADDRESS PhysicalAddress);

typedef struct _WALK_RESULT
{
    UINT64 *Entry;
    PAGE_LEVEL PageLevel;
} WALK_RESULT;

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
);

STATUS API SystemPagingUnmapPages
(
    IN UINT64 PageMapLevel4PhysicalAddress, 
    IN UINT64 VirtualAddress, 
    IN UINT64 PageCount,
    IN SYSTEM_PAGING_FREE_PAGES FreePages,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

STATUS API SystemPagingQuery
(
    IN UINT64 PageMapLevel4PhysicalAddress, 
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType,
    IN SYSTEM_PAGING_PHYSICAL_TO_VIRTUAL PhysicalToVirtual
);

#endif /* _SYSTEM_PAGING_H_ */
