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

#ifndef SYSYTEM_MEMORY_BOOTSTRAP_SETUP_H
#define SYSYTEM_MEMORY_BOOTSTRAP_SETUP_H

#include "platform_types.h"

typedef struct _SYSTEM_MEMORY_BOOTSTRAP_INFORMATION
{
    VIRTUAL_ADDRESS KernelBaseAddress;
    VIRTUAL_ADDRESS DirectMapBaseAddress;
    VIRTUAL_ADDRESS StackBaseAddress;
    PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress;
    PHYSICAL_ADDRESS MemoryDescriptorRegions;
    UINT64 MemoryDescriptorRegionCount;
    PHYSICAL_ADDRESS BootstapAllocatorReservedRegionStartAddress;
    UINT64 BootstapAllocatorReservedNumberOfPages;
} SYSTEM_MEMORY_BOOTSTRAP_INFORMATION;


STATUS API SystemMemoryBootstrapSetupHigherHalfKernel(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

#endif /* SYSYTEM_MEMORY_BOOTSTRAP_SETUP_H */
