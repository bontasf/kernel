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

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "system_physical_memory.h"

#include "utils.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_PHYSICAL_MEMORY"

#define SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER 20

#define SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG (1ULL << 0ULL)
#define SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG (1ULL << 1ULL)
#define SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE (1ULL << 20ULL)   /* 4 GiB: the 32-bit DMA limit */

#define SYSTEM_PHYSICAL_MEMORY_TRAMPOLINE_MAXIMUM_ADDRESS (1 * 1024 * 1024)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef enum _SYSTEM_PHYSICAL_MEMORY_ZONE
{
    SystemPhysicalMemoryZoneLow,      /* below 4 GiB */
    SystemPhysicalMemoryZoneHigh,     /* 4 GiB and above */
    SystemPhysicalMemoryZoneCount
} SYSTEM_PHYSICAL_MEMORY_ZONE;

typedef struct _SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA;

typedef struct _SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA
{
    UINT32 ReferenceCount;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *Next;
    UINT8 Order;
    UINT8 Flags;
    UINT16 Reserved1;
    UINT32 Reserved2;
} SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA;

COMPILE_ASSERT((1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1)) <= SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE, SYSTEM_PHYSICAL_MEMORY_BUDDY_BLOCK_FITS_IN_ZONE);

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *SystemPhysicalMemoryPageFrameMetadata = NULL_PTR;
static UINT64 SystemPhysicalMemoryTotalNumberOfPages = 0;
static PHYSICAL_ADDRESS SystemPhysicalMemoryTrampolinePhysicalAddress = 0;

static SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *SystemPhysicalMemoryOrderFreeList[SystemPhysicalMemoryZoneCount][SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER];

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemPhysicalMemoryCheckAllocateRequest(IN CONST CHAR16 *FunctionName, IN CONST PHYSICAL_ADDRESS *PhysicalAddress, IN UINT64 PageCount);
static STATUS API SystemPhysicalMemoryCheckAllocatedBlock(IN CONST CHAR16 *FunctionName, IN PHYSICAL_ADDRESS PhysicalAddress, OUT UINT64 *PageIndex);
static STATUS API SystemPhysicalMemoryInsertOrder(IN UINT64 PageIndex, IN UINT8 Order);
static STATUS API SystemPhysicalMemoryProcessFreeRun(IN UINT64 FirstFreePage, IN UINT64 PageCount);
static STATUS API SystemPhysicalMemoryRemoveFreeBlock(IN UINT64 PageIndex, IN UINT8 Order);
static STATUS API SystemPhysicalMemoryIsPageFree(IN UINT64 PageIndex, OUT BOOLEAN *IsFree);
static STATUS API SystemPhysicalMemoryMergeFreeBlock(IN UINT64 PageIndex);
static STATUS API SystemPhysicalMemoryAllocatePagesFromZone(IN SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone, OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPhysicalMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;
    UINT64 PageFrameMetadataNumberOfPages = 0;
    PHYSICAL_ADDRESS PageFrameMetadataPhysicalAddress = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptors = NULL_PTR;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptor = NULL_PTR;
    PHYSICAL_ADDRESS MemoryDescriptorStartAddress = 0;
    UINT64 MemoryDescriptorPageCount = 0;
    UINT64 FirstFreePage = 0;
    UINT64 LastFreePage = 0;
    BOOLEAN IsFreeRun = FALSE;
    BOOLEAN PageIsFree = FALSE;
    UINT64 FirstPageIndex = 0;
    UINT64 FirstPageFrameMetadata = 0;
    UINT64 FirstBootstrapMemoryPage = 0;
    PHYSICAL_ADDRESS TrampolineCandidate = 0;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"Init: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        LOG_ERROR(u"Init: memory descriptor regions address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegionCount)
    {
        LOG_ERROR(u"Init: memory descriptor region count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    SystemPhysicalMemoryTotalNumberOfPages = 0;

    for (UINT64 MemoryZoneIndex = 0; MemoryZoneIndex < SystemPhysicalMemoryZoneCount; MemoryZoneIndex ++)
    {
        for (UINT64 OrderIndex = 0; OrderIndex < SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER; ++OrderIndex)
        {
            SystemPhysicalMemoryOrderFreeList[MemoryZoneIndex][OrderIndex] = NULL_PTR;
        }
    }

    MemoryDescriptors = (MEMORY_REGION_DESCRIPTOR *)PhysicalToVirtual(BootstrapInformation->MemoryDescriptorRegions);
    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if (SystemPhysicalMemoryTotalNumberOfPages < ((MemoryDescriptor->PhysicalStart / SYSTEM_MEMORY_PAGE_SIZE) + MemoryDescriptor->PageCount))
        {
            SystemPhysicalMemoryTotalNumberOfPages = (MemoryDescriptor->PhysicalStart / SYSTEM_MEMORY_PAGE_SIZE) + MemoryDescriptor->PageCount;
        }
    }

    PageFrameMetadataNumberOfPages = ((SystemPhysicalMemoryTotalNumberOfPages * sizeof(SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA)) + SYSTEM_MEMORY_PAGE_SIZE - 1) / SYSTEM_MEMORY_PAGE_SIZE;
    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if (MemoryDescriptor->Type == MemoryUsable)
        {
            /* Page 0 stays unused for NULL, so a descriptor at 0 offers its second page */
            if (0 == MemoryDescriptor->PhysicalStart)
            {
                TrampolineCandidate = SYSTEM_MEMORY_PAGE_SIZE;
            }
            else
            {
                TrampolineCandidate = MemoryDescriptor->PhysicalStart;
            }

            if ((0 == SystemPhysicalMemoryTrampolinePhysicalAddress) &&
                (MemoryDescriptor->PhysicalStart < SYSTEM_PHYSICAL_MEMORY_TRAMPOLINE_MAXIMUM_ADDRESS) &&
                (MemoryDescriptor->PhysicalStart != BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress) &&
                (((TrampolineCandidate - MemoryDescriptor->PhysicalStart) / SYSTEM_MEMORY_PAGE_SIZE) < MemoryDescriptor->PageCount) &&
                ((TrampolineCandidate + SYSTEM_MEMORY_PAGE_SIZE) <= SYSTEM_PHYSICAL_MEMORY_TRAMPOLINE_MAXIMUM_ADDRESS))
            {
                SystemPhysicalMemoryTrampolinePhysicalAddress = TrampolineCandidate;
            }
            else
            {
                if (MemoryDescriptor->PhysicalStart == BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress)
                {
                    MemoryDescriptorStartAddress = MemoryDescriptor->PhysicalStart + (BootstrapInformation->BootstrapAllocatorReservedNumberOfPages * SYSTEM_MEMORY_PAGE_SIZE);
                    MemoryDescriptorPageCount = MemoryDescriptor->PageCount - BootstrapInformation->BootstrapAllocatorReservedNumberOfPages;
                }
                else
                {
                    MemoryDescriptorStartAddress = MemoryDescriptor->PhysicalStart;
                    MemoryDescriptorPageCount = MemoryDescriptor->PageCount;
                }

                if ((PageFrameMetadataNumberOfPages <= MemoryDescriptorPageCount) && (0 != MemoryDescriptorStartAddress))
                {
                    if (PageFrameMetadataPhysicalAddress < MemoryDescriptorStartAddress)
                    {
                        PageFrameMetadataPhysicalAddress = MemoryDescriptorStartAddress;
                    }
                }
            }
        }
    }

    if (0 == PageFrameMetadataPhysicalAddress)
    {
        LOG_ERROR(u"Init: no usable region holds the %u pages of frame records", PageFrameMetadataNumberOfPages);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    if (0 == SystemPhysicalMemoryTrampolinePhysicalAddress)
    {
        LOG_ERROR(u"Init: no usable page below %x for starting cores", (UINT64)SYSTEM_PHYSICAL_MEMORY_TRAMPOLINE_MAXIMUM_ADDRESS);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    SystemPhysicalMemoryPageFrameMetadata = (SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *)PhysicalToVirtual(PageFrameMetadataPhysicalAddress);
    MemorySet(SystemPhysicalMemoryPageFrameMetadata, 0, PageFrameMetadataNumberOfPages * SYSTEM_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex = 0; PageIndex < SystemPhysicalMemoryTotalNumberOfPages; PageIndex ++)
    {
        SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
    }

    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if ((MemoryDescriptor->Type == MemoryUsable) && (MemoryDescriptor->PageCount > 0))
        {
            FirstPageIndex = MemoryDescriptor->PhysicalStart / SYSTEM_MEMORY_PAGE_SIZE;
            for (UINT64 PageIndex = 0; PageIndex < MemoryDescriptor->PageCount; ++PageIndex)
            {
                SystemPhysicalMemoryPageFrameMetadata[FirstPageIndex + PageIndex].Flags &= ~SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
            }
        }
    }

    /* Mark Page Frame Information as reserved */
    FirstPageFrameMetadata = PageFrameMetadataPhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE;
    for (UINT64 PageIndex = 0; PageIndex < PageFrameMetadataNumberOfPages; PageIndex ++)
    {
        SystemPhysicalMemoryPageFrameMetadata[FirstPageFrameMetadata + PageIndex].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
    }

    /* Mark Bootstrap Memory as reserved */
    FirstBootstrapMemoryPage = BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress / SYSTEM_MEMORY_PAGE_SIZE;
    for (UINT64 PageIndex = 0; PageIndex < BootstrapInformation->BootstrapAllocatorReservedNumberOfPages; PageIndex ++)
    {
        SystemPhysicalMemoryPageFrameMetadata[FirstBootstrapMemoryPage + PageIndex].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
    }

    /* Mark trampoline Memory as reserved */
    SystemPhysicalMemoryPageFrameMetadata[SystemPhysicalMemoryTrampolinePhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;

    /* Mark Zero Page as reserved (NULL_PTR protection) */
    SystemPhysicalMemoryPageFrameMetadata[0].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;

    /* Process Page Frame Metadata Order arrays */
    for (UINT64 PageIndex = 0; PageIndex < SystemPhysicalMemoryTotalNumberOfPages; PageIndex ++)
    {
        PageIsFree = ((SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG) == 0ULL);
        if (TRUE == PageIsFree)
        {
            if (FALSE == IsFreeRun)
            {
                IsFreeRun = TRUE;
                FirstFreePage = PageIndex;
            }
            LastFreePage = PageIndex;
        }
        else
        {
            if (TRUE == IsFreeRun)
            {
                Status = SystemPhysicalMemoryProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
                if (E_OK != Status)
                {
                    goto Cleanup;
                }
                IsFreeRun = FALSE;
            }
        }
    }

    if (TRUE == IsFreeRun)
    {
        Status = SystemPhysicalMemoryProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePages(OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddressResult = 0;

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePages: physical address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePages: physical address output is not 0 on entry: %x", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageCount) || (PageCount > (1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1))))
    {
        LOG_ERROR(u"AllocatePages: page count %u is 0 or more than the largest block of %u pages", PageCount, 1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocateRequest(u"AllocatePages", PhysicalAddress, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneHigh, &PhysicalAddressResult, PageCount);
    if (E_OUT_OF_MEMORY == Status)
    {
        Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"AllocatePages: %u pages could not be allocated, status %x", PageCount, Status);
        goto Cleanup;
    }

    *PhysicalAddress = PhysicalAddressResult;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePagesBelow4GiB(OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddressResult = 0;

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePagesBelow4GiB: physical address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePagesBelow4GiB: physical address output is not 0 on entry: %x", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageCount) || (PageCount > (1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1))))
    {
        LOG_ERROR(u"AllocatePagesBelow4GiB: page count %u is 0 or more than the largest block of %u pages", PageCount, 1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocateRequest(u"AllocatePagesBelow4GiB", PhysicalAddress, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AllocatePagesBelow4GiB: %u pages could not be allocated, status %x", PageCount, Status);
        goto Cleanup;
    }

    *PhysicalAddress = PhysicalAddressResult;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryFreePages(IN OUT PHYSICAL_ADDRESS *PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"FreePages: physical address pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == *PhysicalAddress) || (0 != (*PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"FreePages: physical address %x is 0 or not page aligned", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocatedBlock(u"FreePages", *PhysicalAddress, &PageIndex);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount--;
    if (0 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags &= ~SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG;
        Status = SystemPhysicalMemoryMergeFreeBlock(PageIndex);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

    *PhysicalAddress = 0;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryIncreaseReferenceCount(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;

    if ((0 == PhysicalAddress) || (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"IncreaseReferenceCount: physical address %x is 0 or not page aligned", PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocatedBlock(u"IncreaseReferenceCount", PhysicalAddress, &PageIndex);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order)
    {
        LOG_ERROR(u"IncreaseReferenceCount: %x is a block of %u frames, only single frames can be shared", PhysicalAddress, 1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0xFFFFFFFF == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        LOG_ERROR(u"IncreaseReferenceCount: reference count of %x would overflow", PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount++;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryDecreaseReferenceCount(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;

    if ((0 == PhysicalAddress) || (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"DecreaseReferenceCount: physical address %x is 0 or not page aligned", PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocatedBlock(u"DecreaseReferenceCount", PhysicalAddress, &PageIndex);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (1 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        Status = SystemPhysicalMemoryFreePages(&PhysicalAddress);
    }
    else
    {
        SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount--;
    }

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryGetTrampolinePage(OUT PHYSICAL_ADDRESS *PhysicalAddress)
{
    STATUS Status = E_OK;

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"GetTrampolinePage: physical address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"GetTrampolinePage: physical address output is not 0 on entry: %x", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemPhysicalMemoryTrampolinePhysicalAddress)
    {
        LOG_ERROR(u"GetTrampolinePage: no trampoline page, the frame allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *PhysicalAddress = SystemPhysicalMemoryTrampolinePhysicalAddress;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryGetBlockPageCount
(
    IN PHYSICAL_ADDRESS PhysicalAddress,
    OUT UINT64 *PageCount
)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;

    if (NULL_PTR == PageCount)
    {
        LOG_ERROR(u"GetBlockPageCount: page count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PhysicalAddress) || (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"GetBlockPageCount: physical address %x is 0 or not page aligned", PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocatedBlock(u"GetBlockPageCount", PhysicalAddress, &PageIndex);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *PageCount = 1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPhysicalMemoryCheckAllocateRequest(IN CONST CHAR16 *FunctionName, IN CONST PHYSICAL_ADDRESS *PhysicalAddress, IN UINT64 PageCount)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckAllocateRequest: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"%s: physical address output is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"%s: physical address output is not 0 on entry: %x", FunctionName, *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"%s: page count is 0", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageCount > (1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1)))
    {
        LOG_ERROR(u"%s: %u pages is more than the largest block of %u pages", FunctionName, PageCount, 1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"%s: the frame allocator is not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryCheckAllocatedBlock(IN CONST CHAR16 *FunctionName, IN PHYSICAL_ADDRESS PhysicalAddress, OUT UINT64 *PageIndex)
{
    STATUS Status = E_OK;
    UINT64 Index = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckAllocatedBlock: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PageIndex)
    {
        LOG_ERROR(u"%s: page index output is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"%s: the frame allocator is not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((0 == PhysicalAddress) || (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"%s: physical address %x is 0 or not page aligned", FunctionName, PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Index = PhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE;
    if (Index >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        LOG_ERROR(u"%s: physical address %x is beyond the last frame", FunctionName, PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == (SystemPhysicalMemoryPageFrameMetadata[Index].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG))
    {
        LOG_ERROR(u"%s: %x is not the start of an allocated block", FunctionName, PhysicalAddress);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (0 != (Index % (1ULL << SystemPhysicalMemoryPageFrameMetadata[Index].Order)))
    {
        LOG_ERROR(u"%s: %x is not aligned to its block of order %u", FunctionName, PhysicalAddress, (UINT64)SystemPhysicalMemoryPageFrameMetadata[Index].Order);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemPhysicalMemoryPageFrameMetadata[Index].ReferenceCount)
    {
        LOG_ERROR(u"%s: %x is allocated but has no reference", FunctionName, PhysicalAddress);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *PageIndex = Index;

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryInsertOrder(IN UINT64 PageIndex, IN UINT8 Order)
{
    STATUS Status = E_OK;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;
    SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone = SystemPhysicalMemoryZoneLow;

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"InsertOrder: the frame allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (Order >= SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER)
    {
        LOG_ERROR(u"InsertOrder: order %u is not below %u", (UINT64)Order, (UINT64)SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((PageIndex >= SystemPhysicalMemoryTotalNumberOfPages) || ((1ULL << Order) > (SystemPhysicalMemoryTotalNumberOfPages - PageIndex)))
    {
        LOG_ERROR(u"InsertOrder: block at page %u of order %u passes the last frame", PageIndex, (UINT64)Order);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (PageIndex % (1ULL << Order)))
    {
        LOG_ERROR(u"InsertOrder: page %u is not aligned to order %u", PageIndex, (UINT64)Order);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageIndex >= SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = SystemPhysicalMemoryZoneHigh;
    }

    PageIndexFrameMetadata = &SystemPhysicalMemoryPageFrameMetadata[PageIndex];
    PageIndexFrameMetadata->Order = Order;
    PageIndexFrameMetadata->Next = SystemPhysicalMemoryOrderFreeList[MemoryZone][Order];
    SystemPhysicalMemoryOrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata;

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryProcessFreeRun(IN UINT64 FirstFreePage, IN UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 MaximumAlignment = 0;
    UINT64 SizeLimit = 0;
    UINT8 Order = 0;
    UINT64 OrderNumberOfBlocks = 0;

    if (0 == PageCount)
    {
        LOG_ERROR(u"ProcessFreeRun: page count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((FirstFreePage >= SystemPhysicalMemoryTotalNumberOfPages) || (PageCount > (SystemPhysicalMemoryTotalNumberOfPages - FirstFreePage)))
    {
        LOG_ERROR(u"ProcessFreeRun: %u pages from page %u pass the last frame", PageCount, FirstFreePage);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while (PageCount > 0)
    {
        MaximumAlignment = CountTrailingZeros(FirstFreePage);
        SizeLimit = FloorLog2(PageCount);
        Order = MaximumAlignment;
        if (Order > SizeLimit)
        {
            Order = SizeLimit;
        }
        if (Order >= SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER)
        {
            Order = SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1;
        }

        OrderNumberOfBlocks = 1ULL << Order;
        Status = SystemPhysicalMemoryInsertOrder(FirstFreePage, Order);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
        FirstFreePage += OrderNumberOfBlocks;
        PageCount -= OrderNumberOfBlocks;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryRemoveFreeBlock(IN UINT64 PageIndex, IN UINT8 Order)
{
    STATUS Status = E_OK;
    SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone = SystemPhysicalMemoryZoneLow;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *RemovedPageFrame = NULL_PTR;

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"RemoveFreeBlock: the frame allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (PageIndex >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        LOG_ERROR(u"RemoveFreeBlock: page %u is beyond the last frame", PageIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Order >= SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER)
    {
        LOG_ERROR(u"RemoveFreeBlock: order %u is not below %u", (UINT64)Order, (UINT64)SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageIndex >= SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = SystemPhysicalMemoryZoneHigh;
    }

    PageIndexFrameMetadata = SystemPhysicalMemoryOrderFreeList[MemoryZone][Order];
    if (NULL_PTR == PageIndexFrameMetadata)
    {
        LOG_ERROR(u"RemoveFreeBlock: page %u is not on the list of order %u, which is empty", PageIndex, (UINT64)Order);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (PageIndex == (UINT64)(PageIndexFrameMetadata - SystemPhysicalMemoryPageFrameMetadata))
    {
        SystemPhysicalMemoryOrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata->Next;
        PageIndexFrameMetadata->Next = NULL_PTR;
        Status = E_OK;
        goto Cleanup;
    }

    while ((NULL_PTR != PageIndexFrameMetadata->Next) && (PageIndex != (UINT64)(PageIndexFrameMetadata->Next - SystemPhysicalMemoryPageFrameMetadata)))
    {
        PageIndexFrameMetadata = PageIndexFrameMetadata->Next;
    }

    if (NULL_PTR == PageIndexFrameMetadata->Next)
    {
        LOG_ERROR(u"RemoveFreeBlock: page %u is not on the list of order %u", PageIndex, (UINT64)Order);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    RemovedPageFrame = PageIndexFrameMetadata->Next;
    PageIndexFrameMetadata->Next = PageIndexFrameMetadata->Next->Next;
    RemovedPageFrame->Next = NULL_PTR;
    RemovedPageFrame->Order = 0;
    RemovedPageFrame->ReferenceCount = 0;

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryIsPageFree(IN UINT64 PageIndex, OUT BOOLEAN *IsFree)
{
    STATUS Status = E_OK;

    if (NULL_PTR == IsFree)
    {
        LOG_ERROR(u"IsPageFree: result output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"IsPageFree: the frame allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *IsFree = (PageIndex < SystemPhysicalMemoryTotalNumberOfPages) &&
              (0 == ((SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG | SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG) & SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags)) &&
              (0 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount);

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryMergeFreeBlock(IN UINT64 PageIndex)
{
    STATUS Status = E_OK;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;
    UINT8 CurrentOrder = 0;
    UINT64 BuddyIndex = 0;
    BOOLEAN IsFree = FALSE;

    if (NULL_PTR == SystemPhysicalMemoryPageFrameMetadata)
    {
        LOG_ERROR(u"MergeFreeBlock: the frame allocator is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (PageIndex >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        LOG_ERROR(u"MergeFreeBlock: page %u is beyond the last frame", PageIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryIsPageFree(PageIndex, &IsFree);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (FALSE == IsFree)
    {
        LOG_ERROR(u"MergeFreeBlock: page %u is not free", PageIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    PageIndexFrameMetadata = &SystemPhysicalMemoryPageFrameMetadata[PageIndex];
    CurrentOrder = PageIndexFrameMetadata->Order;
    if (CurrentOrder >= SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER)
    {
        LOG_ERROR(u"MergeFreeBlock: page %u has order %u", PageIndex, (UINT64)CurrentOrder);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while (CurrentOrder < (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1))
    {
        BuddyIndex = PageIndex ^ (1ULL << CurrentOrder);
        Status = SystemPhysicalMemoryIsPageFree(BuddyIndex, &IsFree);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        if ((FALSE == IsFree) || (CurrentOrder != SystemPhysicalMemoryPageFrameMetadata[BuddyIndex].Order))
        {
            break;
        }

        Status = SystemPhysicalMemoryRemoveFreeBlock(BuddyIndex, CurrentOrder);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        PageIndex &= ~(1ULL << CurrentOrder);
        CurrentOrder++;
    }

    Status = SystemPhysicalMemoryInsertOrder(PageIndex, CurrentOrder);

Cleanup:
    return Status;
}

static STATUS API SystemPhysicalMemoryAllocatePagesFromZone(IN SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone, OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;
    UINT8 AllocatedOrder = 0;
    UINT8 FoundOrder = 0;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;

    if ((SystemPhysicalMemoryZoneLow != MemoryZone) && (SystemPhysicalMemoryZoneHigh != MemoryZone))
    {
        LOG_ERROR(u"AllocatePagesFromZone: unknown zone %u", (UINT64)MemoryZone);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePagesFromZone: physical address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"AllocatePagesFromZone: physical address output is not 0 on entry: %x", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageCount) || (PageCount > (1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1))))
    {
        LOG_ERROR(u"AllocatePagesFromZone: page count %u is 0 or more than the largest block of %u pages", PageCount, 1ULL << (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryCheckAllocateRequest(u"AllocatePagesFromZone", PhysicalAddress, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    AllocatedOrder = CeilLog2(PageCount);
    FoundOrder = AllocatedOrder;

    while ((FoundOrder < SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER) && (NULL_PTR == SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder]))
    {
        FoundOrder++;
    }

    if (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER == FoundOrder)
    {
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    /* Remove from Order Free List */
    PageIndexFrameMetadata = SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder];
    SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder] = SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder]->Next;
    PageIndexFrameMetadata->Next = NULL_PTR;
    PageIndex = (UINT64)(PageIndexFrameMetadata - SystemPhysicalMemoryPageFrameMetadata);

    /* Add remaining memory back into the Order Free List */
    while (FoundOrder > AllocatedOrder)
    {
        FoundOrder --;
        Status = SystemPhysicalMemoryInsertOrder(PageIndex + (1ULL << FoundOrder), FoundOrder);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

    PageIndexFrameMetadata->Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG;
    PageIndexFrameMetadata->Order = AllocatedOrder;
    PageIndexFrameMetadata->ReferenceCount = 1;
    MemorySet((VOID *)PhysicalToVirtual(PageIndex * SYSTEM_MEMORY_PAGE_SIZE),
              0U,
              (1ULL << AllocatedOrder) * SYSTEM_MEMORY_PAGE_SIZE);

    *PhysicalAddress = PageIndex * SYSTEM_MEMORY_PAGE_SIZE;

Cleanup:
    return Status;
}
