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

#include "system_dma_region.h"

#include "system_memory_types.h"
#include "system_log.h"
#include "system_physical_memory.h"
#include "system_virtual_range.h"
#include "system_virtual_memory.h"
#include "system_slab.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DMA_REGION"

/* DMA regions live in root entry 323 of the address space */
#define SYSTEM_DMA_REGION_REGION_BASE    (0xFFFFA18000000000ULL)
#define SYSTEM_DMA_REGION_REGION_SIZE    (1ULL << 39)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DMA_REGION
{
    VIRTUAL_ADDRESS VirtualAddress;
    PHYSICAL_ADDRESS PhysicalAddress;
    UINT64 DeviceAddress;
    UINT64 PageCount;
    UINT64 ReservedByteCount;
} SYSTEM_DMA_REGION;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_VIRTUAL_RANGE_REGION *SystemDmaRegionRangeRegion = NULL_PTR;

static SYSTEM_VIRTUAL_MEMORY_SPACE *SystemDmaRegionKernelSpace = NULL_PTR;

static SYSTEM_SLAB_CACHE *SystemDmaRegionRecordCache = NULL_PTR;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDmaRegionInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;
    BOOLEAN IsUndoNeeded = FALSE;

    if (NULL_PTR != SystemDmaRegionRangeRegion)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    IsUndoNeeded = TRUE;
    Status = SystemVirtualMemoryGetKernelSpace(&SystemDmaRegionKernelSpace);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel space failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate
    (
        &SystemDmaRegionRangeRegion,
        SYSTEM_DMA_REGION_REGION_BASE,
        SYSTEM_DMA_REGION_REGION_SIZE / SYSTEM_MEMORY_PAGE_SIZE
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the DMA range region failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&Arena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemDmaRegionRecordCache, Arena, u"DMAR", sizeof(SYSTEM_DMA_REGION));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    if ((E_OK != Status) && (TRUE == IsUndoNeeded))
    {
        if (NULL_PTR != SystemDmaRegionRecordCache)
        {
            (VOID) SystemSlabCacheDestroy(&SystemDmaRegionRecordCache);
            SystemDmaRegionRecordCache = NULL_PTR;
        }

        if (NULL_PTR != SystemDmaRegionRangeRegion)
        {
            (VOID) SystemVirtualRangeRegionDestroy(&SystemDmaRegionRangeRegion);
            SystemDmaRegionRangeRegion = NULL_PTR;
        }

        SystemDmaRegionKernelSpace = NULL_PTR;
    }

    return Status;
}

STATUS API SystemDmaRegionCreate(OUT SYSTEM_DMA_REGION **Region, IN UINT64 ByteCount, IN UINT64 Flags)
{
    STATUS Status = E_OK;
    UINT64 PageCount = 0;
    UINT64 BlockPageCount = 0;
    PHYSICAL_ADDRESS PhysicalAddress = 0;
    VIRTUAL_ADDRESS VirtualAddress = 0;
    VOID *RecordObject = NULL_PTR;
    SYSTEM_DMA_REGION *Record = NULL_PTR;

    if (NULL_PTR == SystemDmaRegionRangeRegion)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"Create: region output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Region)
    {
        LOG_ERROR(u"Create: output is not NULL on entry: %x", (UINT64)*Region);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"Create: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (Flags & ~SYSTEM_DMA_REGION_FLAG_BELOW_4GIB))
    {
        LOG_ERROR(u"Create: unknown flags %x", Flags);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageCount = ByteCount / SYSTEM_MEMORY_PAGE_SIZE;
    if (0 != (ByteCount % SYSTEM_MEMORY_PAGE_SIZE))
    {
        PageCount = PageCount + 1;
    }

    Status = SystemSlabAllocate(SystemDmaRegionRecordCache, &RecordObject);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: taking a region record failed with status %x", Status);
        goto Cleanup;
    }

    if (0 != (Flags & SYSTEM_DMA_REGION_FLAG_BELOW_4GIB))
    {
        Status = SystemPhysicalMemoryAllocatePagesBelow4GiB(&PhysicalAddress, PageCount);
    }
    else
    {
        Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, PageCount);
    }
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no block of %u pages for %u bytes, flags %x, status %x", PageCount, ByteCount, Flags, Status);
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryGetBlockPageCount(PhysicalAddress, &BlockPageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: reading the block size of %x failed with status %x", PhysicalAddress, Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeAllocate(SystemDmaRegionRangeRegion, &VirtualAddress, BlockPageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no range of %u pages, status %x", BlockPageCount, Status);
        goto Cleanup;
    }

    Status = SystemVirtualMemoryMapPages
    (
        SystemDmaRegionKernelSpace,
        VirtualAddress,
        PhysicalAddress,
        BlockPageCount,
        SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE,
        MemoryCacheWriteBack
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: mapping %u pages of %x at %x failed with status %x", BlockPageCount, PhysicalAddress, VirtualAddress, Status);
        goto Cleanup;
    }

    Record = (SYSTEM_DMA_REGION *)RecordObject;
    Record->VirtualAddress = VirtualAddress;
    Record->PhysicalAddress = PhysicalAddress;
    Record->DeviceAddress = PhysicalAddress;
    Record->PageCount = BlockPageCount;
    Record->ReservedByteCount = 0;

    *Region = Record;

Cleanup:
    if (E_OK != Status)
    {
        if (0 != VirtualAddress)
        {
            (VOID) SystemVirtualRangeFree(SystemDmaRegionRangeRegion, &VirtualAddress);
        }

        if (0 != PhysicalAddress)
        {
            (VOID) SystemPhysicalMemoryFreePages(&PhysicalAddress);
        }

        if (NULL_PTR != RecordObject)
        {
            (VOID) SystemSlabFree(SystemDmaRegionRecordCache, &RecordObject);
        }
    }

    return Status;
}

STATUS API SystemDmaRegionReserve
(
    IN SYSTEM_DMA_REGION *Region,
    IN UINT64 ByteCount,
    IN UINT64 Alignment,
    OUT VIRTUAL_ADDRESS *VirtualAddress,
    OUT UINT64 *DeviceAddress
)
{
    STATUS Status = E_OK;
    UINT64 Total = 0;
    UINT64 Start = 0;
    UINT64 Aligned = 0;
    UINT64 Offset = 0;

    if (NULL_PTR == SystemDmaRegionRangeRegion)
    {
        LOG_ERROR(u"Reserve: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"Reserve: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"Reserve: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == Alignment) || (0 != (Alignment & (Alignment - 1))))
    {
        LOG_ERROR(u"Reserve: alignment %x is not a power of two", Alignment);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualAddress)
    {
        LOG_ERROR(u"Reserve: virtual address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *VirtualAddress)
    {
        LOG_ERROR(u"Reserve: virtual address output is not 0 on entry: %x", *VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == DeviceAddress)
    {
        LOG_ERROR(u"Reserve: device address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *DeviceAddress)
    {
        LOG_ERROR(u"Reserve: device address output is not 0 on entry: %x", *DeviceAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDmaRegionRecordCache, Region);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Reserve: %x is not a DMA region, status %x", (UINT64)Region, Status);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Total = Region->PageCount * SYSTEM_MEMORY_PAGE_SIZE;
    Start = Region->DeviceAddress + Region->ReservedByteCount;
    Aligned = (Start + Alignment - 1) & ~(Alignment - 1);
    Offset = Aligned - Region->DeviceAddress;

    if ((Offset > Total) || (ByteCount > (Total - Offset)))
    {
        LOG_ERROR(u"Reserve: %u bytes aligned to %x do not fit, %u of %u bytes are reserved", ByteCount, Alignment, Region->ReservedByteCount, Total);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    *VirtualAddress = Region->VirtualAddress + Offset;
    *DeviceAddress = Region->DeviceAddress + Offset;
    Region->ReservedByteCount = Offset + ByteCount;

Cleanup:
    return Status;
}

STATUS API SystemDmaRegionGetInformation
(
    IN CONST SYSTEM_DMA_REGION *Region,
    OUT VIRTUAL_ADDRESS *VirtualAddress,
    OUT UINT64 *DeviceAddress,
    OUT UINT64 *ByteCount,
    OUT UINT64 *ReservedByteCount
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == SystemDmaRegionRangeRegion)
    {
        LOG_ERROR(u"GetInformation: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"GetInformation: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualAddress)
    {
        LOG_ERROR(u"GetInformation: virtual address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *VirtualAddress)
    {
        LOG_ERROR(u"GetInformation: virtual address output is not 0 on entry: %x", *VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == DeviceAddress)
    {
        LOG_ERROR(u"GetInformation: device address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *DeviceAddress)
    {
        LOG_ERROR(u"GetInformation: device address output is not 0 on entry: %x", *DeviceAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == ByteCount)
    {
        LOG_ERROR(u"GetInformation: byte count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *ByteCount)
    {
        LOG_ERROR(u"GetInformation: byte count output is not 0 on entry: %u", *ByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == ReservedByteCount)
    {
        LOG_ERROR(u"GetInformation: reserved byte count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *ReservedByteCount)
    {
        LOG_ERROR(u"GetInformation: reserved byte count output is not 0 on entry: %u", *ReservedByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDmaRegionRecordCache, Region);
    if (E_OK != Status)
    {
        LOG_ERROR(u"GetInformation: %x is not a DMA region, status %x", (UINT64)Region, Status);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *VirtualAddress = Region->VirtualAddress;
    *DeviceAddress = Region->DeviceAddress;
    *ByteCount = Region->PageCount * SYSTEM_MEMORY_PAGE_SIZE;
    *ReservedByteCount = Region->ReservedByteCount;

Cleanup:
    return Status;
}

STATUS API SystemDmaRegionDestroy(IN OUT SYSTEM_DMA_REGION **Region)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_DMA_REGION *Record = NULL_PTR;
    VIRTUAL_ADDRESS RangeAddress = 0;
    UINT64 RangePageCount = 0;
    UINT64 BlockPageCount = 0;
    PHYSICAL_ADDRESS PagePhysicalAddress = 0;
    VIRTUAL_ADDRESS VirtualAddress = 0;
    PHYSICAL_ADDRESS PhysicalAddress = 0;
    VOID *RecordObject = NULL_PTR;

    if (NULL_PTR == SystemDmaRegionRangeRegion)
    {
        LOG_ERROR(u"Destroy: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"Destroy: region pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Region)
    {
        LOG_ERROR(u"Destroy: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDmaRegionRecordCache, *Region);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: %x is not a DMA region, status %x", (UINT64)*Region, Status);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == (*Region)->PageCount)
    {
        LOG_ERROR(u"Destroy: region has 0 pages, it was never created");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((*Region)->DeviceAddress != (*Region)->PhysicalAddress)
    {
        LOG_ERROR(u"Destroy: device address %x does not match physical %x", (*Region)->DeviceAddress, (*Region)->PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Record = *Region;
    Status = SystemVirtualRangeFindContaining(SystemDmaRegionRangeRegion, Record->VirtualAddress, &RangeAddress, &RangePageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: finding the range of %x failed with status %x", Record->VirtualAddress, Status);
        goto Cleanup;
    }

    if ((RangeAddress != Record->VirtualAddress) || (RangePageCount != Record->PageCount))
    {
        LOG_ERROR(u"Destroy: region %x of %u pages does not match its range %x of %u pages", Record->VirtualAddress, Record->PageCount, RangeAddress, RangePageCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryGetBlockPageCount(Record->PhysicalAddress, &BlockPageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: reading the block size of %x failed with status %x", Record->PhysicalAddress, Status);
        goto Cleanup;
    }

    if (BlockPageCount != Record->PageCount)
    {
        LOG_ERROR(u"Destroy: region has %u pages, its block has %u", Record->PageCount, BlockPageCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 PageIndex = 0; PageIndex < Record->PageCount; PageIndex ++)
    {
        PagePhysicalAddress = 0;
        Status = SystemVirtualMemoryQuery
        (
            SystemDmaRegionKernelSpace,
            Record->VirtualAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE),
            &PagePhysicalAddress,
            NULL_PTR,
            NULL_PTR
        );
        if (E_OK != Status)
        {
            LOG_ERROR(u"Destroy: page %u of region %x is not mapped, status %x", PageIndex, Record->VirtualAddress, Status);
            goto Cleanup;
        }

        if (PagePhysicalAddress != (Record->PhysicalAddress + (PageIndex * SYSTEM_MEMORY_PAGE_SIZE)))
        {
            LOG_ERROR(u"Destroy: page %u of region %x maps %x, not its own frame", PageIndex, Record->VirtualAddress, PagePhysicalAddress);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    Status = SystemVirtualMemoryUnmapPages(SystemDmaRegionKernelSpace, Record->VirtualAddress, Record->PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: unmapping %u pages at %x failed with status %x", Record->PageCount, Record->VirtualAddress, Status);
        goto Cleanup;
    }

    VirtualAddress = Record->VirtualAddress;
    PhysicalAddress = Record->PhysicalAddress;
    RecordObject = Record;
    *Region = NULL_PTR;

    FreeStatus = SystemVirtualRangeFree(SystemDmaRegionRangeRegion, &VirtualAddress);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"Destroy: freeing the range at %x failed with status %x", VirtualAddress, FreeStatus);
        Status = E_NOT_OK;
    }

    FreeStatus = SystemPhysicalMemoryFreePages(&PhysicalAddress);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"Destroy: freeing the frames at %x failed with status %x", PhysicalAddress, FreeStatus);
        Status = E_NOT_OK;
    }

    FreeStatus = SystemSlabFree(SystemDmaRegionRecordCache, &RecordObject);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"Destroy: freeing the record %x failed with status %x", (UINT64)RecordObject, FreeStatus);
        Status = E_NOT_OK;
    }

Cleanup:
    return Status;
}
