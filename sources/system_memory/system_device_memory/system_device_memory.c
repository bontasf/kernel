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

#include "system_device_memory.h"

#include "system_log.h"
#include "system_virtual_range.h"
#include "system_virtual_memory.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DEVICE_MEMORY"

/* Device registers live in root entry 352 of the address space */
#define SYSTEM_DEVICE_MEMORY_REGION_BASE    (0xFFFFB00000000000ULL)
#define SYSTEM_DEVICE_MEMORY_REGION_SIZE    (1ULL << 39)

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_VIRTUAL_RANGE_REGION *SystemDeviceMemoryRegion = NULL_PTR;

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemDeviceMemoryKernelSpace = NULL_PTR;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDeviceMemoryInit(VOID)
{
    STATUS Status = E_OK;

    if (NULL_PTR != SystemDeviceMemoryRegion)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryGetKernelSpace(&SystemDeviceMemoryKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate
    (
        &SystemDeviceMemoryRegion,
        SYSTEM_DEVICE_MEMORY_REGION_BASE,
        SYSTEM_DEVICE_MEMORY_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the device region failed with status %x", Status);
        SystemDeviceMemoryKernelSpace = NULL_PTR;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDeviceMemoryMap
(
    OUT VIRTUAL_ADDRESS *VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 ByteCount,
    IN MEMORY_CACHE_TYPE MemoryCacheType
)
{
    STATUS Status = E_OK;
    UINT64 Offset = 0;
    UINT64 FirstPage = 0;
    UINT64 PageCount = 0;
    VIRTUAL_ADDRESS Base = 0;

    if (NULL_PTR == SystemDeviceMemoryRegion)
    {
        LOG_ERROR(u"Map: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualAddress)
    {
        LOG_ERROR(u"Map: virtual address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *VirtualAddress)
    {
        LOG_ERROR(u"Map: virtual address output is not 0 on entry: %x", *VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"Map: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (ByteCount > (0xFFFFFFFFFFFFFFFFULL - PhysicalAddress))
    {
        LOG_ERROR(u"Map: %u bytes from %x run past the top of the address space", ByteCount, PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (ByteCount > SYSTEM_DEVICE_MEMORY_REGION_SIZE)
    {
        LOG_ERROR(u"Map: %u bytes is larger than the device region", ByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Offset = PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE;
    FirstPage = PhysicalAddress - Offset;
    PageCount = (Offset + ByteCount + SYSTEM_MEMORY_PAGE_SIZE - 1) / SYSTEM_MEMORY_PAGE_SIZE;

    Status = SystemVirtualRangeAllocate(SystemDeviceMemoryRegion, &Base, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Map: no range of %u pages for %x + %u bytes, status %x", PageCount, PhysicalAddress, ByteCount, Status);
        goto Cleanup;
    }

    Status = SystemVirtualMemoryMapPages
    (
        SystemDeviceMemoryKernelSpace,
        Base,
        FirstPage,
        PageCount,
        SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
        MemoryCacheType
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Map: mapping %u pages of %x failed with status %x", PageCount, FirstPage, Status);
        (VOID) SystemVirtualRangeFree(SystemDeviceMemoryRegion, &Base);
        goto Cleanup;
    }

    *VirtualAddress = Base + Offset;

Cleanup:
    return Status;
}

STATUS API SystemDeviceMemoryUnmap(IN OUT VIRTUAL_ADDRESS *VirtualAddress)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS BaseAddress = 0;
    UINT64 PageCount = 0;

    if (NULL_PTR == SystemDeviceMemoryRegion)
    {
        LOG_ERROR(u"Unmap: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualAddress)
    {
        LOG_ERROR(u"Unmap: virtual address pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == *VirtualAddress)
    {
        LOG_ERROR(u"Unmap: virtual address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindContaining(SystemDeviceMemoryRegion, *VirtualAddress, &BaseAddress, &PageCount);
    if (E_NOT_FOUND == Status)
    {
        LOG_ERROR(u"Unmap: %x is not a device memory address", *VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"Unmap: finding the range of %x failed with status %x", *VirtualAddress, Status);
        goto Cleanup;
    }

    if ((*VirtualAddress - BaseAddress) >= SYSTEM_MEMORY_PAGE_SIZE)
    {
        LOG_ERROR(u"Unmap: %x is not the start of a device mapping, the mapping starts at %x", *VirtualAddress, BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryUnmapPages(SystemDeviceMemoryKernelSpace, BaseAddress, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Unmap: unmapping %u pages at %x failed with status %x", PageCount, BaseAddress, Status);
        goto Cleanup;
    }

    *VirtualAddress = 0;
    Status = SystemVirtualRangeFree(SystemDeviceMemoryRegion, &BaseAddress);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Unmap: freeing the range at %x failed with status %x", BaseAddress, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}
