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

#include "system_memory_bootstrap_allocator.h"
#include "system_memory_types.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR
{
    PHYSICAL_ADDRESS StartAddress;
    UINT64 PageCapacity;
    UINT64 NumberOfUsedPages;
    BOOLEAN IsClosed;
} SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR SystemMemoryBootstrapAllocatorState = { 0 };

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemMemoryBootstrapAllocatorInit(IN MEMORY_REGION_DESCRIPTOR *MemoryRegionDescriptor, IN UINT64 MemoryRegionDescriptorCount, IN UINT64 PageCapacity)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS HighestFittingAddress = 0U;

    if ((NULL_PTR == MemoryRegionDescriptor) || (0 == MemoryRegionDescriptorCount))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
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

    SystemMemoryBootstrapAllocatorState.StartAddress = HighestFittingAddress;
    SystemMemoryBootstrapAllocatorState.PageCapacity = PageCapacity;
    SystemMemoryBootstrapAllocatorState.NumberOfUsedPages = 0;

Cleanup:
    return Status;
}

STATUS API SystemMemoryBootstrapAllocatorTake(OUT PHYSICAL_ADDRESS *StartAddress, IN UINT64 NumberOfPages)
{
    STATUS Status = E_OK;

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (SystemMemoryBootstrapAllocatorState.NumberOfUsedPages + NumberOfPages > SystemMemoryBootstrapAllocatorState.PageCapacity)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *StartAddress = SystemMemoryBootstrapAllocatorState.StartAddress + SYSTEM_MEMORY_PAGE_SIZE * SystemMemoryBootstrapAllocatorState.NumberOfUsedPages;
    SystemMemoryBootstrapAllocatorState.NumberOfUsedPages += NumberOfPages;

Cleanup:
    return Status;
}

STATUS API SystemMemoryBootstrapAllocatorClose(OUT PHYSICAL_ADDRESS *ReservedRegionStartAddress, OUT UINT64 *ReservedRegionNumberOfPages)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == ReservedRegionStartAddress) || (NULL_PTR == ReservedRegionNumberOfPages))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *ReservedRegionStartAddress = SystemMemoryBootstrapAllocatorState.StartAddress;
    *ReservedRegionNumberOfPages = SystemMemoryBootstrapAllocatorState.NumberOfUsedPages;
    SystemMemoryBootstrapAllocatorState.IsClosed = TRUE;

Cleanup:
    return Status;
}
