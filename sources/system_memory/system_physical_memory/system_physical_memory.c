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

static VOID API SystemPhysicalMemoryInsertOrder(UINT64 PageIndex, UINT8 Order);
static VOID API SystemPhysicalMemoryProcessFreeRun(UINT64 FirstFreePage, UINT64 PageCount);
static VOID API SystemPhysicalMemoryRemoveFreeBlock(UINT64 PageIndex, UINT8 Order);
static BOOLEAN SystemPhysicalMemoryIsPageFree(UINT64 PageIndex);
static VOID API SystemPhysicalMemoryMergeFreeBlock(UINT64 PageIndex);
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

    SystemPhysicalMemoryTotalNumberOfPages = 0;

    if (NULL_PTR == BootstrapInformation)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == BootstrapInformation->MemoryDescriptorRegions)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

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
            SystemPhysicalMemoryTotalNumberOfPages = ((MemoryDescriptor->PhysicalStart / SYSTEM_MEMORY_PAGE_SIZE) + MemoryDescriptor->PageCount);
        }
    }

    PageFrameMetadataNumberOfPages = (SystemPhysicalMemoryTotalNumberOfPages * sizeof(SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA) + SYSTEM_MEMORY_PAGE_SIZE - 1) / SYSTEM_MEMORY_PAGE_SIZE;
    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if (MemoryDescriptor->Type == MemoryUsable)
        {
            /**
             * @todo Check if there would still be space after the bootstrap infromation to allocate one trampoline page
             */
            if ((0 == SystemPhysicalMemoryTrampolinePhysicalAddress) &&
                (MemoryDescriptor->PhysicalStart < SYSTEM_PHYSICAL_MEMORY_TRAMPOLINE_MAXIMUM_ADDRESS) &&
                (MemoryDescriptor->PhysicalStart != BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress))
            {
                if (0 == MemoryDescriptor->PhysicalStart)
                {
                    SystemPhysicalMemoryTrampolinePhysicalAddress = 0x1000;
                }
                else
                {
                    SystemPhysicalMemoryTrampolinePhysicalAddress = MemoryDescriptor->PhysicalStart;
                }
            }
            else
            {
                if (MemoryDescriptor->PhysicalStart == BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress)
                {
                    MemoryDescriptorStartAddress = MemoryDescriptor->PhysicalStart + BootstrapInformation->BootstrapAllocatorReservedNumberOfPages * SYSTEM_MEMORY_PAGE_SIZE;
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
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == SystemPhysicalMemoryTrampolinePhysicalAddress)
    {
        Status = E_NOT_OK;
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
            UINT64 FirstPageIndex = MemoryDescriptor->PhysicalStart / SYSTEM_MEMORY_PAGE_SIZE;
            for (UINT64 PageIndex = 0; PageIndex < MemoryDescriptor->PageCount; ++PageIndex)
            {
                SystemPhysicalMemoryPageFrameMetadata[FirstPageIndex + PageIndex].Flags &= (~SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG);
            }
        }
    }

    /* Mark Page Frame Information as reserved */
    UINT64 FirstPageFrameMetadata = (PageFrameMetadataPhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex = 0; PageIndex < PageFrameMetadataNumberOfPages; PageIndex ++)
    {
        SystemPhysicalMemoryPageFrameMetadata[FirstPageFrameMetadata + PageIndex].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
    }

    /* Mark Bootstrap Memory as reserved */
    UINT64 FirstBootstrapMemoryPage = (BootstrapInformation->BootstrapAllocatorReservedRegionStartAddress / SYSTEM_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex = 0; PageIndex < BootstrapInformation->BootstrapAllocatorReservedNumberOfPages; PageIndex ++)
    {
        SystemPhysicalMemoryPageFrameMetadata[FirstBootstrapMemoryPage + PageIndex].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;
    }

    /* Mark trampoline Memory as reserved */
    SystemPhysicalMemoryPageFrameMetadata[SystemPhysicalMemoryTrampolinePhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;

    /* Mark Zero Page as reserved (NULL_PTR protection) */
    SystemPhysicalMemoryPageFrameMetadata[0].Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG;

    /* Process Page Frame Metadata Order arrays */
    UINT64 FirstFreePage = 0;
    UINT64 LastFreePage = 0;
    BOOLEAN IsFreeRun = FALSE;
    for (UINT64 PageIndex = 0; PageIndex < SystemPhysicalMemoryTotalNumberOfPages; PageIndex ++)
    {
        BOOLEAN SystemPhysicalMemoryIsPageFree = ((SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG) == 0ULL);
        if (TRUE == SystemPhysicalMemoryIsPageFree)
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
                SystemPhysicalMemoryProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
                IsFreeRun = FALSE;
            }
        }
    }

    if (TRUE == IsFreeRun)
    {
        SystemPhysicalMemoryProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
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
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL != *PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneHigh, &PhysicalAddressResult, PageCount);
    if (E_OK != Status)
    {
        Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    *PhysicalAddress = PhysicalAddressResult;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != PhysicalAddress)
        {
            *PhysicalAddress = 0;
        }
    }
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePagesBelow4GiB(OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddressResult = 0;

    if (NULL_PTR == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL != *PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemPhysicalMemoryAllocatePagesFromZone(SystemPhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }
    *PhysicalAddress = PhysicalAddressResult;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != PhysicalAddress)
        {
            *PhysicalAddress = 0;
        }
    }
    return Status;
}

STATUS API SystemPhysicalMemoryFreePages(IN OUT PHYSICAL_ADDRESS *PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = 0;

    if (NULL_PTR == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == *PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != ((*PhysicalAddress) % SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageIndex = (*PhysicalAddress) / SYSTEM_MEMORY_PAGE_SIZE;
    if (PageIndex >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (*PhysicalAddress) % ((1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order) * SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount--;
    if (0 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags &= (~SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG);
        MemorySet((VOID *)PhysicalToVirtual(PageIndex * SYSTEM_MEMORY_PAGE_SIZE),
                    0U,
                    (1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order) * SYSTEM_MEMORY_PAGE_SIZE);
        SystemPhysicalMemoryMergeFreeBlock(PageIndex);
    }

    *PhysicalAddress = 0;
Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryIncreaseReferenceCount(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = PhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE;

    if (0 == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (PageIndex >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != PhysicalAddress % ((1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order) * SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount++;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryDecreaseReferenceCount(IN PHYSICAL_ADDRESS PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = PhysicalAddress / SYSTEM_MEMORY_PAGE_SIZE;

    if (0 == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (PageIndex >= SystemPhysicalMemoryTotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags & SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != PhysicalAddress % ((1ULL << SystemPhysicalMemoryPageFrameMetadata[PageIndex].Order) * SYSTEM_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }


    if (1 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount)
    {
        SystemPhysicalMemoryFreePages(&PhysicalAddress);
    }
    else
    {
        SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount--;
    }

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePool(OUT VOID **Buffer, IN CONST UINT64 Size)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddress = 0;

    Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, (Size + SYSTEM_MEMORY_PAGE_SIZE - 1) / SYSTEM_MEMORY_PAGE_SIZE);
    if (E_OK == Status)
    {
        *Buffer = (VOID *)PhysicalAddress;
    }
    else
    {
        *Buffer = NULL_PTR;
    }

    return Status;
}

STATUS API SystemPhysicalMemoryFreePool(IN OUT VOID **Buffer, IN CONST UINT64 Size)
{
    (void) Size;
    return SystemPhysicalMemoryFreePages((PHYSICAL_ADDRESS *)Buffer);
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static VOID API SystemPhysicalMemoryInsertOrder(UINT64 PageIndex, UINT8 Order)
{
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = &SystemPhysicalMemoryPageFrameMetadata[PageIndex];
    SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone = SystemPhysicalMemoryZoneLow;
    if (PageIndex >= SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = SystemPhysicalMemoryZoneHigh;
    }
    PageIndexFrameMetadata->Order = Order;
    PageIndexFrameMetadata->Next = SystemPhysicalMemoryOrderFreeList[MemoryZone][Order];
    SystemPhysicalMemoryOrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata;
}

static VOID API SystemPhysicalMemoryProcessFreeRun(UINT64 FirstFreePage, UINT64 PageCount)
{
    UINT64 MaximumAlignment = 0;
    UINT64 SizeLimit = 0;
    UINT8 Order = 0;
    UINT64 OrderNumberOfBlocks = 0;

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

        OrderNumberOfBlocks = (1ULL << Order);
        SystemPhysicalMemoryInsertOrder(FirstFreePage, Order);
        FirstFreePage += OrderNumberOfBlocks;
        PageCount -= OrderNumberOfBlocks;
    }
}

static VOID API SystemPhysicalMemoryRemoveFreeBlock(UINT64 PageIndex, UINT8 Order)
{
    SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone = SystemPhysicalMemoryZoneLow;
    if (PageIndex >= SYSTEM_PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = SystemPhysicalMemoryZoneHigh;
    }
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = SystemPhysicalMemoryOrderFreeList[MemoryZone][Order];
    if (NULL_PTR == PageIndexFrameMetadata)
    {
        return;
    }

    if (PageIndex == (UINT64)(PageIndexFrameMetadata - SystemPhysicalMemoryPageFrameMetadata))
    {
        SystemPhysicalMemoryOrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata->Next;
        PageIndexFrameMetadata->Next = NULL_PTR;
        return;
    }

    while ((NULL_PTR != PageIndexFrameMetadata->Next) && (PageIndex != (UINT64)(PageIndexFrameMetadata->Next - SystemPhysicalMemoryPageFrameMetadata)))
    {
        PageIndexFrameMetadata = PageIndexFrameMetadata->Next;
    }

    if (NULL_PTR == PageIndexFrameMetadata->Next)
    {
        return;
    }

    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *RemovedPageFrame = PageIndexFrameMetadata->Next;
    PageIndexFrameMetadata->Next = PageIndexFrameMetadata->Next->Next;
    RemovedPageFrame->Next = NULL_PTR;
    RemovedPageFrame->Order = 0;
    RemovedPageFrame->ReferenceCount = 0;
}

static BOOLEAN SystemPhysicalMemoryIsPageFree(UINT64 PageIndex)
{
    return (PageIndex < SystemPhysicalMemoryTotalNumberOfPages) &&
           (0 == ((SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_RESERVED_FLAG | SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG) & SystemPhysicalMemoryPageFrameMetadata[PageIndex].Flags)) &&
           (0 == SystemPhysicalMemoryPageFrameMetadata[PageIndex].ReferenceCount);
}

static VOID API SystemPhysicalMemoryMergeFreeBlock(UINT64 PageIndex)
{
    if (FALSE == SystemPhysicalMemoryIsPageFree(PageIndex))
    {
        return;
    }

    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = &(SystemPhysicalMemoryPageFrameMetadata[PageIndex]);
    UINT8 CurrentOrder = PageIndexFrameMetadata->Order;
    UINT64 BuddyIndex = PageIndex ^ (1ULL << CurrentOrder);

    while ((CurrentOrder < (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER - 1)) && (SystemPhysicalMemoryIsPageFree(BuddyIndex) && (CurrentOrder == SystemPhysicalMemoryPageFrameMetadata[BuddyIndex].Order)))
    {
        SystemPhysicalMemoryRemoveFreeBlock(BuddyIndex, CurrentOrder);

        PageIndex &= (~(1ULL << CurrentOrder));
        CurrentOrder++;
        BuddyIndex = PageIndex ^ (1ULL << CurrentOrder);
    }

    SystemPhysicalMemoryInsertOrder(PageIndex, CurrentOrder);
}

static STATUS API SystemPhysicalMemoryAllocatePagesFromZone(IN SYSTEM_PHYSICAL_MEMORY_ZONE MemoryZone, OUT PHYSICAL_ADDRESS *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddressResult = 0;
    UINT64 PageIndex = 0;
    UINT8 AllocatedOrder = 0;
    UINT8 FoundOrder = 0;
    SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;

    if (NULL_PTR == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL != *PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0ULL == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    AllocatedOrder = CeilLog2(PageCount);
    FoundOrder = AllocatedOrder;

    if (AllocatedOrder >= SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    while ((FoundOrder < SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER) && (NULL_PTR == SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder]))
    {
        FoundOrder++;
    }

    if (SYSTEM_PHYSICAL_MEMORY_HIGHEST_ORDER == FoundOrder)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    /* Remove from Order Free List */
    PageIndexFrameMetadata = SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder];
    SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder] = SystemPhysicalMemoryOrderFreeList[MemoryZone][FoundOrder]->Next;
    PageIndexFrameMetadata->Next = NULL_PTR;
    PageIndex = (UINT64)(PageIndexFrameMetadata - SystemPhysicalMemoryPageFrameMetadata);

    /* Add remaning memory back into the Order Free List */
    while (FoundOrder > AllocatedOrder)
    {
        FoundOrder --;
        SystemPhysicalMemoryInsertOrder(PageIndex + (1ULL << FoundOrder), FoundOrder);
    }

    PageIndexFrameMetadata->Flags |= SYSTEM_PHYSICAL_MEMORY_PAGE_FRAME_USED_FLAG;
    PageIndexFrameMetadata->Order = AllocatedOrder;
    PageIndexFrameMetadata->ReferenceCount = 1;

    PhysicalAddressResult = PageIndex * SYSTEM_MEMORY_PAGE_SIZE;
    *PhysicalAddress = PhysicalAddressResult;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != PhysicalAddress)
        {
            *PhysicalAddress = 0;
        }
    }
    return Status;
}
