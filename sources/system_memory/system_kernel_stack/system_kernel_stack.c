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

#include "system_kernel_stack.h"

#include "system_memory_types.h"
#include "system_log.h"
#include "system_virtual_range.h"
#include "system_virtual_memory.h"
#include "system_physical_memory.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_KERNEL_STACK"

/* Kernel stacks live in root entry 322 of the address space */
#define SYSTEM_KERNEL_STACK_REGION_BASE     (0xFFFFA10000000000ULL)
#define SYSTEM_KERNEL_STACK_REGION_SIZE     (1ULL << 39)

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_VIRTUAL_RANGE_REGION *SystemKernelStackRegion = NULL_PTR;

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemKernelStackKernelSpace = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemKernelStackReleasePages(IN VIRTUAL_ADDRESS Base, IN UINT64 PageCount);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemKernelStackInit(VOID)
{
    STATUS Status = E_OK;

    if (NULL_PTR != SystemKernelStackRegion)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryGetKernelSpace(&SystemKernelStackKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate
    (
        &SystemKernelStackRegion,
        SYSTEM_KERNEL_STACK_REGION_BASE,
        SYSTEM_KERNEL_STACK_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the stack region failed with status %x", Status);
        SystemKernelStackKernelSpace = NULL_PTR;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemKernelStackCreate(OUT VIRTUAL_ADDRESS *StackTop, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 MappedPages = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;
    VIRTUAL_ADDRESS BaseAddress = 0;

    if (NULL_PTR == SystemKernelStackRegion)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == StackTop)
    {
        LOG_ERROR(u"Create: stack top output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *StackTop)
    {
        LOG_ERROR(u"Create: stack top output is not 0 on entry: %x", *StackTop);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"Create: page count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeAllocate(SystemKernelStackRegion, &BaseAddress, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no range of %u pages, status %x", PageCount, Status);
        goto Cleanup;
    }

    while ((MappedPages < PageCount) && (E_OK == Status))
    {
        PagePhysicalAddress = 0;
        Status = SystemPhysicalMemoryAllocatePages(&PagePhysicalAddress, 1);
        if (E_OK == Status)
        {
            Status = SystemVirtualMemoryMapPages
            (
                SystemKernelStackKernelSpace,
                BaseAddress + (MappedPages * SYSTEM_MEMORY_PAGE_SIZE),
                PagePhysicalAddress,
                1,
                SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
                MemoryCacheWriteBack
            );
            if (E_OK == Status)
            {
                MappedPages = MappedPages + 1;
            }
            else
            {
                (VOID) SystemPhysicalMemoryFreePages(&PagePhysicalAddress);
            }
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: page %u of %u failed with status %x, undoing", MappedPages, PageCount, Status);
        if ((0 == MappedPages) || (E_OK == SystemKernelStackReleasePages(BaseAddress, MappedPages)))
        {
            (VOID) SystemVirtualRangeFree(SystemKernelStackRegion, &BaseAddress);
        }
        goto Cleanup;
    }

    *StackTop = BaseAddress + (PageCount * SYSTEM_MEMORY_PAGE_SIZE);

Cleanup:
    return Status;
}

STATUS API SystemKernelStackDestroy(IN OUT VIRTUAL_ADDRESS *StackTop)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS BaseAddress = 0;
    UINT64 PageCount = 0;
    VIRTUAL_ADDRESS PageAddress = 0;

    if (NULL_PTR == SystemKernelStackRegion)
    {
        LOG_ERROR(u"Destroy: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == StackTop)
    {
        LOG_ERROR(u"Destroy: stack top pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == *StackTop) || (0 != (*StackTop % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"Destroy: stack top %x is 0 or not page aligned", *StackTop);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindContaining(SystemKernelStackRegion, *StackTop - 1, &BaseAddress, &PageCount);
    if (E_NOT_FOUND == Status)
    {
        LOG_ERROR(u"Destroy: %x is not the top of a stack", *StackTop);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: finding the stack of %x failed with status %x", *StackTop - 1, Status);
        goto Cleanup;
    }

    if ((BaseAddress + (PageCount * SYSTEM_MEMORY_PAGE_SIZE)) != *StackTop)
    {
        LOG_ERROR(u"Destroy: %x lies inside the stack %x of %u pages, it is not its top", *StackTop, BaseAddress, PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex ++)
    {
        PageAddress = BaseAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        if (E_OK != SystemVirtualMemoryQuery(SystemKernelStackKernelSpace, PageAddress, NULL_PTR, NULL_PTR, NULL_PTR))
        {
            LOG_ERROR(u"Destroy: page %u of stack %x is not mapped, nothing is freed", PageIndex, BaseAddress);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    Status = SystemKernelStackReleasePages(BaseAddress, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: stack %x could not be taken apart, its range is kept", BaseAddress);
        goto Cleanup;
    }

    Status = SystemVirtualRangeFree(SystemKernelStackRegion, &BaseAddress);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: giving back the range of stack %x failed with status %x", *StackTop, Status);
        goto Cleanup;
    }

    *StackTop = 0;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemKernelStackReleasePages(IN VIRTUAL_ADDRESS Base, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    STATUS PageStatus = E_OK;
    VIRTUAL_ADDRESS PageAddress = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;

    if ((0 == Base) || (0 != (Base % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"ReleasePages: base %x is 0 or not page aligned", Base);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"ReleasePages: page count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 PageIndex = 0; PageIndex < PageCount; PageIndex ++)
    {
        PageAddress = Base + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE);
        PagePhysicalAddress = 0;
        PageStatus = SystemVirtualMemoryQuery(SystemKernelStackKernelSpace, PageAddress, &PagePhysicalAddress, NULL_PTR, NULL_PTR);
        if (E_OK != PageStatus)
        {
            LOG_ERROR(u"ReleasePages: page %x: reading its frame failed with status %x", PageAddress, PageStatus);
            Status = E_NOT_OK;
        }
        else
        {
            PageStatus = SystemVirtualMemoryUnmapPages(SystemKernelStackKernelSpace, PageAddress, 1);
            if (E_OK != PageStatus)
            {
                LOG_ERROR(u"ReleasePages: page %x: unmapping failed with status %x, its frame is kept", PageAddress, PageStatus);
                Status = E_NOT_OK;
            }
            else
            {
                PageStatus = SystemPhysicalMemoryFreePages(&PagePhysicalAddress);
                if (E_OK != PageStatus)
                {
                    LOG_ERROR(u"ReleasePages: page %x: freeing frame %x failed with status %x", PageAddress, PagePhysicalAddress, PageStatus);
                    Status = E_NOT_OK;
                }
            }
        }
    }

Cleanup:
    return Status;
}
