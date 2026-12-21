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

#include "system_memory_bootstrap_allocator.h"

#define PAGE_SIZE 4096

typedef struct _SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR
{
    PHYSICAL_ADDRESS StartAddress;
    UINT64 PageCapacity;
    UINT64 NumberOfUsedPages;
    BOOLEAN IsClosed;
} SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR;

static SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR BootstrapAllocator = { 0 };

STATUS API SystemMemoryBootstrapAllocatorInit(IN MEMORY_REGION_DESCRIPTOR *MemoryRegionDescriptor, IN UINT64 MemoryRegionDescriptorCount, IN UINT64 PageCapacity)
{
    STATUS Status = E_OK;
    UINT64 HighestFittingAddress = 0U;

    if ((NULL_PTR == MemoryRegionDescriptor) || (0 == MemoryRegionDescriptorCount))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (TRUE == BootstrapAllocator.IsClosed)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < MemoryRegionDescriptorCount; MemoryDescriptorIndex ++)
    {
        if ((MemoryRegionDescriptor[MemoryDescriptorIndex].PageCount >= PageCapacity) && 
            (MemoryUsable == MemoryRegionDescriptor[MemoryDescriptorIndex].Type))
        {
            if (HighestFittingAddress < MemoryRegionDescriptor[MemoryDescriptorIndex].PhysicalStart)
            {
                HighestFittingAddress = MemoryRegionDescriptor[MemoryDescriptorIndex].PhysicalStart;
            }
        }
    }

    if (0 == HighestFittingAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    BootstrapAllocator.StartAddress = HighestFittingAddress;
    BootstrapAllocator.PageCapacity = PageCapacity;
    BootstrapAllocator.NumberOfUsedPages = 0;

Cleanup:
    return Status;
}

STATUS API SystemMemoryBootstrapAllocatorTake(OUT UINT64 *StartAddress, IN UINT64 NumberOfPages)
{
    STATUS Status = E_OK;

    if (TRUE == BootstrapAllocator.IsClosed)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (BootstrapAllocator.NumberOfUsedPages + NumberOfPages > BootstrapAllocator.PageCapacity)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *StartAddress = BootstrapAllocator.StartAddress + PAGE_SIZE * BootstrapAllocator.NumberOfUsedPages;
    BootstrapAllocator.NumberOfUsedPages += NumberOfPages;
Cleanup:
    return Status;
}

STATUS API SystemMemoryBootstrapAllocatorClose(OUT PHYSICAL_ADDRESS* BootstapAllocatorReservedRegionStartAddress, OUT UINT64 *BootstapAllocatorReservedRegionNumberOfPages)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == BootstapAllocatorReservedRegionStartAddress) || (NULL_PTR == BootstapAllocatorReservedRegionNumberOfPages))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (TRUE == BootstrapAllocator.IsClosed)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *BootstapAllocatorReservedRegionStartAddress = BootstrapAllocator.StartAddress;
    *BootstapAllocatorReservedRegionNumberOfPages = BootstrapAllocator.NumberOfUsedPages;
    BootstrapAllocator.IsClosed = TRUE;
Cleanup:
    return Status;
}
