/*
 * Copyright (C) 2024, 2026 Sebastiano-Florin Bonta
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

#ifndef _SYSTEM_PHYSICAL_MEMORY_H_
#define _SYSTEM_PHYSICAL_MEMORY_H_

#include "platform_types.h"
#include "system_memory_types.h"
#include "system_memory_bootstrap_setup.h"

#define PHYSICAL_MEMORY_PAGE_SIZE 4096

STATUS API SystemPhysicalMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

STATUS API SystemPhysicalMemoryAllocatePages(OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount);

STATUS API SystemPhysicalMemoryAllocatePagesBelow4GiB(OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount);

STATUS API SystemPhysicalMemoryFreePages(IN OUT UINT64 *PhysicalAddress);

STATUS API SystemPhysicalMemoryIncreaseReferenceCount(UINT64 PhysicalAddress);

STATUS API SystemPhysicalMemoryDecreaseReferenceCount(UINT64 PhysicalAddress);

STATUS API SystemPhysicalMemoryAllocatePool(OUT VOID **Buffer, IN CONST UINT64 Size);

STATUS API SystemPhysicalMemoryFreePool(IN OUT VOID **Buffer, IN CONST UINT64 Size);

#endif /* _SYSTEM_PHYSICAL_MEMORY_H_ */
