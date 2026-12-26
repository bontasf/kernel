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
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_MEMORY_BOOTSTRAP_ALLOCATOR"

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

    if (NULL_PTR == MemoryRegionDescriptor)
    {
        LOG_ERROR(u"Init: memory region descriptor array is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == MemoryRegionDescriptorCount)
    {
        LOG_ERROR(u"Init: memory region descriptor count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCapacity)
    {
        LOG_ERROR(u"Init: page capacity is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
    {
        LOG_ERROR(u"Init: allocator is already closed");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (0 != SystemMemoryBootstrapAllocatorState.StartAddress)
    {
        LOG_ERROR(u"Init: allocator is already initialized at %x", SystemMemoryBootstrapAllocatorState.StartAddress);
        Status = E_NOT_SUPPORTED;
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
        LOG_ERROR(u"Init: no usable region holds %u pages", PageCapacity);
        Status = E_OUT_OF_MEMORY;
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

    if (NULL_PTR == StartAddress)
    {
        LOG_ERROR(u"Take: start address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *StartAddress)
    {
        LOG_ERROR(u"Take: start address output is not 0 on entry: %x", *StartAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == NumberOfPages)
    {
        LOG_ERROR(u"Take: number of pages is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemMemoryBootstrapAllocatorState.StartAddress)
    {
        LOG_ERROR(u"Take: allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
    {
        LOG_ERROR(u"Take: allocator is closed");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NumberOfPages > (SystemMemoryBootstrapAllocatorState.PageCapacity - SystemMemoryBootstrapAllocatorState.NumberOfUsedPages))
    {
        LOG_ERROR(u"Take: %u pages requested, %u of %u left", NumberOfPages,
                  SystemMemoryBootstrapAllocatorState.PageCapacity - SystemMemoryBootstrapAllocatorState.NumberOfUsedPages,
                  SystemMemoryBootstrapAllocatorState.PageCapacity);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    *StartAddress = SystemMemoryBootstrapAllocatorState.StartAddress + (SYSTEM_MEMORY_PAGE_SIZE * SystemMemoryBootstrapAllocatorState.NumberOfUsedPages);
    SystemMemoryBootstrapAllocatorState.NumberOfUsedPages += NumberOfPages;

Cleanup:
    return Status;
}

STATUS API SystemMemoryBootstrapAllocatorClose(OUT PHYSICAL_ADDRESS *ReservedRegionStartAddress, OUT UINT64 *ReservedRegionNumberOfPages)
{
    STATUS Status = E_OK;

    if (NULL_PTR == ReservedRegionStartAddress)
    {
        LOG_ERROR(u"Close: reserved region start address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == ReservedRegionNumberOfPages)
    {
        LOG_ERROR(u"Close: reserved region number of pages output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemMemoryBootstrapAllocatorState.StartAddress)
    {
        LOG_ERROR(u"Close: allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (TRUE == SystemMemoryBootstrapAllocatorState.IsClosed)
    {
        LOG_ERROR(u"Close: allocator is already closed");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *ReservedRegionStartAddress = SystemMemoryBootstrapAllocatorState.StartAddress;
    *ReservedRegionNumberOfPages = SystemMemoryBootstrapAllocatorState.NumberOfUsedPages;
    SystemMemoryBootstrapAllocatorState.IsClosed = TRUE;

Cleanup:
    return Status;
}
