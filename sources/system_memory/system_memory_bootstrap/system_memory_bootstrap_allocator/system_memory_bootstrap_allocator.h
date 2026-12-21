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

#ifndef SYSYTEM_MEMORY_BOOTSTRAP_ALLOCATOR_H
#define SYSYTEM_MEMORY_BOOTSTRAP_ALLOCATOR_H

#include "platform_types.h"

STATUS API SystemMemoryBootstrapAllocatorInit(IN MEMORY_REGION_DESCRIPTOR *MemoryRegionDescriptor, IN UINT64 MemoryRegionDescriptorCount, IN UINT64 NumberOfPagesNeeded);

STATUS API SystemMemoryBootstrapAllocatorTake(OUT UINT64 *StartAddress, IN UINT64 NumberOfPages);

STATUS API SystemMemoryBootstrapAllocatorClose(OUT PHYSICAL_ADDRESS* BootstapAllocatorReservedRegionStartAddress, OUT UINT64 *BootstapAllocatorReservedRegionNumberOfPages);

#endif /* SYSYTEM_MEMORY_BOOTSTRAP_ALLOCATOR_H */
