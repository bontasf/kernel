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

#include "system_physical_memory.h"

#include "utils.h"
#include "system_log.h"

#define MODULE_TAG u"SYSTEM_PHYSICAL_MEMORY"

#define HIGHEST_ORDER 20

#define PAGE_FRAME_METADATA_RESERVED_FLAG (1ULL << 0ULL)
#define PAGE_FRAME_METADATA_USED_FLAG (1ULL << 1ULL)
#define PHYSICAL_MEMORY_LOW_ZONE_END_PAGE   (1ULL << 20ULL)   /* 4 GiB: the 32-bit DMA limit */

#define TRAMPOLINE_MAX_ADDRESS (1 * 1024 * 1024)

extern VIRTUAL_ADDRESS API PhysicalToVirtual(PHYSICAL_ADDRESS PhysicalAddress);

typedef enum _PHYSICAL_MEMORY_ZONE
{
    PhysicalMemoryZoneLow,      /* below 4 GiB */
    PhysicalMemoryZoneHigh,     /* 4 GiB and above */
    PhysicalMemoryZoneCount
} PHYSICAL_MEMORY_ZONE;

typedef struct _PAGE_FRAME_METADATA PAGE_FRAME_METADATA;

typedef struct _PAGE_FRAME_METADATA
{
    UINT32 ReferenceCount;
    PAGE_FRAME_METADATA *Next;
    UINT8 Order;
    UINT8 Flags;
    UINT16 Reserved1;
    UINT32 Rfu;
} PAGE_FRAME_METADATA;

COMPILE_ASSERT((1ULL << (HIGHEST_ORDER - 1)) <= PHYSICAL_MEMORY_LOW_ZONE_END_PAGE, BUDDY_BLOCK_FITS_IN_ZONE);

static PAGE_FRAME_METADATA* PageFrameMetadata = NULL_PTR;
static UINT64 TotalNumberOfPages = 0;
static UINT64 TrampolinePhysicalAddress = 0;

static PAGE_FRAME_METADATA *OrderFreeList[PhysicalMemoryZoneCount][HIGHEST_ORDER];

static VOID API InsertOrder(UINT64 PageIndex, UINT8 Order);
static VOID API ProcessFreeRun(UINT64 FirstFreePage, UINT64 PageCount);
static VOID API RemoveFreeBlock(UINT64 PageIndex, UINT8 Order);
static VOID API MergeFreeBlock(UINT64 PageIndex);
static STATUS API SystemPhysicalMemoryAllocatePagesFromZone(IN PHYSICAL_MEMORY_ZONE MemoryZone, OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount);

STATUS API SystemPhysicalMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;
    UINT64 PageFrameMetadataNumberOfPages = 0;
    UINT64 PageFrameMetadataPhysicalAddress = 0;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptors = NULL_PTR;
    MEMORY_REGION_DESCRIPTOR *MemoryDescriptor = NULL_PTR;
    UINT64 MemoryDescriptorStartAddress = 0;
    UINT64 MemoryDescriptorPageCount = 0;

    TotalNumberOfPages = 0;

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

    for (UINT64 MemoryZoneIndex = 0; MemoryZoneIndex < PhysicalMemoryZoneCount; MemoryZoneIndex ++)
    {
        for (UINT64 OrderIndex = 0; OrderIndex < HIGHEST_ORDER; ++OrderIndex)
        {
            OrderFreeList[MemoryZoneIndex][OrderIndex] = NULL_PTR;
        }
    }

    MemoryDescriptors = (MEMORY_REGION_DESCRIPTOR *)PhysicalToVirtual(BootstrapInformation->MemoryDescriptorRegions);
    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if (TotalNumberOfPages < ((MemoryDescriptor->PhysicalStart / PHYSICAL_MEMORY_PAGE_SIZE) + MemoryDescriptor->PageCount))
        {
            TotalNumberOfPages = ((MemoryDescriptor->PhysicalStart / PHYSICAL_MEMORY_PAGE_SIZE) + MemoryDescriptor->PageCount);
        }
    }

    PageFrameMetadataNumberOfPages = (TotalNumberOfPages * sizeof(PAGE_FRAME_METADATA) + PHYSICAL_MEMORY_PAGE_SIZE - 1) / PHYSICAL_MEMORY_PAGE_SIZE;
    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if (MemoryDescriptor->Type == MemoryUsable)
        {
            /**
             * @todo Check if there would still be space after the bootstrap infromation to allocate one trampoline page
             */
            if ((0 == TrampolinePhysicalAddress) && 
                (MemoryDescriptor->PhysicalStart < TRAMPOLINE_MAX_ADDRESS) &&
                (MemoryDescriptor->PhysicalStart != BootstrapInformation->BootstapAllocatorReservedRegionStartAddress))
            {
                if (0 == MemoryDescriptor->PhysicalStart)
                {
                    TrampolinePhysicalAddress = 0x1000;
                }
                else
                {
                    TrampolinePhysicalAddress = MemoryDescriptor->PhysicalStart;
                }
            }
            else
            {
                if (MemoryDescriptor->PhysicalStart == BootstrapInformation->BootstapAllocatorReservedRegionStartAddress)
                {
                    MemoryDescriptorStartAddress = MemoryDescriptor->PhysicalStart + BootstrapInformation->BootstapAllocatorReservedNumberOfPages * PHYSICAL_MEMORY_PAGE_SIZE;
                    MemoryDescriptorPageCount = MemoryDescriptor->PageCount - BootstrapInformation->BootstapAllocatorReservedNumberOfPages;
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

    if (0 == TrampolinePhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageFrameMetadata = (PAGE_FRAME_METADATA *)PhysicalToVirtual(PageFrameMetadataPhysicalAddress);
    MemorySet(PageFrameMetadata, 0, PageFrameMetadataNumberOfPages * PHYSICAL_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex = 0 ; PageIndex < TotalNumberOfPages ; PageIndex ++)
    {
        PageFrameMetadata[PageIndex].Flags |= PAGE_FRAME_METADATA_RESERVED_FLAG;
    }

    for (UINT64 MemoryDescriptorIndex = 0; MemoryDescriptorIndex < BootstrapInformation->MemoryDescriptorRegionCount; ++MemoryDescriptorIndex)
    {
        MemoryDescriptor = &MemoryDescriptors[MemoryDescriptorIndex];
        if ((MemoryDescriptor->Type == MemoryUsable) && (MemoryDescriptor->PageCount > 0))
        {
            UINT64 FirstPageIndex = MemoryDescriptor->PhysicalStart / PHYSICAL_MEMORY_PAGE_SIZE;
            for (UINT64 PageIndex = 0; PageIndex < MemoryDescriptor->PageCount; ++PageIndex)
            {
                PageFrameMetadata[FirstPageIndex + PageIndex].Flags &= (~PAGE_FRAME_METADATA_RESERVED_FLAG);
            }
        }
    }

    /* Mark Page Frame Information as reserved */
    UINT64 FirstPageFrameMetadata = (PageFrameMetadataPhysicalAddress / PHYSICAL_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex =  0; PageIndex < PageFrameMetadataNumberOfPages ; PageIndex ++)
    {
        PageFrameMetadata[FirstPageFrameMetadata + PageIndex].Flags |= PAGE_FRAME_METADATA_RESERVED_FLAG;
    }

    /* Mark Bootstrap Memory as reserved */
    UINT64 FirstBootstrapMemoryPage = (BootstrapInformation->BootstapAllocatorReservedRegionStartAddress / PHYSICAL_MEMORY_PAGE_SIZE);
    for (UINT64 PageIndex = 0; PageIndex < BootstrapInformation->BootstapAllocatorReservedNumberOfPages; PageIndex ++)
    {
        PageFrameMetadata[FirstBootstrapMemoryPage + PageIndex].Flags |= PAGE_FRAME_METADATA_RESERVED_FLAG;
    }

    /* Mark trampoline Memory as reserved */
    PageFrameMetadata[TrampolinePhysicalAddress / PHYSICAL_MEMORY_PAGE_SIZE].Flags |= PAGE_FRAME_METADATA_RESERVED_FLAG;

    /* Mark Zero Page as reserved (NULL_PTR protection) */
    PageFrameMetadata[0].Flags |= PAGE_FRAME_METADATA_RESERVED_FLAG;

    /* Process Page Frame Metadata Order arrays */
    UINT64 FirstFreePage = 0;
    UINT64 LastFreePage = 0;
    BOOLEAN IsFreeRun = FALSE;
    for (UINT64 PageIndex = 0 ; PageIndex < TotalNumberOfPages ; PageIndex ++)
    {
        BOOLEAN IsPageFree = ((PageFrameMetadata[PageIndex].Flags & PAGE_FRAME_METADATA_RESERVED_FLAG) == 0ULL);
        if (TRUE == IsPageFree)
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
                ProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
                IsFreeRun = FALSE;
            }
        }
    }

    if (TRUE == IsFreeRun)
    {
        ProcessFreeRun(FirstFreePage, LastFreePage - FirstFreePage + 1);
    }

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePages(OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddressResult = 0;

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

    Status = SystemPhysicalMemoryAllocatePagesFromZone(PhysicalMemoryZoneHigh, &PhysicalAddressResult, PageCount);
    if (E_OK != Status)
    {
        Status = SystemPhysicalMemoryAllocatePagesFromZone(PhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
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

STATUS API SystemPhysicalMemoryAllocatePagesBelow4GiB(OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddressResult = 0;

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

    Status = SystemPhysicalMemoryAllocatePagesFromZone(PhysicalMemoryZoneLow, &PhysicalAddressResult, PageCount);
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

STATUS API SystemPhysicalMemoryFreePages(IN OUT UINT64 *PhysicalAddress)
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

    if (0 != ((*PhysicalAddress) % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageIndex = (*PhysicalAddress) / PHYSICAL_MEMORY_PAGE_SIZE;
    if (PageIndex >= TotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (PageFrameMetadata[PageIndex].Flags & PAGE_FRAME_METADATA_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (*PhysicalAddress) % ((1ULL << PageFrameMetadata[PageIndex].Order) * PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageFrameMetadata[PageIndex].ReferenceCount--;
    if (0 == PageFrameMetadata[PageIndex].ReferenceCount)
    {
        PageFrameMetadata[PageIndex].Flags &= (~PAGE_FRAME_METADATA_USED_FLAG);
        MemorySet((VOID *)PhysicalToVirtual(PageIndex * PHYSICAL_MEMORY_PAGE_SIZE),
                    0U,
                    (1ULL << PageFrameMetadata[PageIndex].Order) * PHYSICAL_MEMORY_PAGE_SIZE);
        MergeFreeBlock(PageIndex);
    }

    *PhysicalAddress = 0;
Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryIncreaseReferenceCount(UINT64 PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = PhysicalAddress / PHYSICAL_MEMORY_PAGE_SIZE;

    if (0 == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (PageIndex >= TotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (PageFrameMetadata[PageIndex].Flags & PAGE_FRAME_METADATA_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != PhysicalAddress % ((1ULL << PageFrameMetadata[PageIndex].Order) * PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    PageFrameMetadata[PageIndex].ReferenceCount++;

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryDecreaseReferenceCount(UINT64 PhysicalAddress)
{
    STATUS Status = E_OK;
    UINT64 PageIndex = PhysicalAddress / PHYSICAL_MEMORY_PAGE_SIZE;

    if (0 == PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (PageIndex >= TotalNumberOfPages)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == (PageFrameMetadata[PageIndex].Flags & PAGE_FRAME_METADATA_USED_FLAG))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != PhysicalAddress % ((1ULL << PageFrameMetadata[PageIndex].Order) * PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == PageFrameMetadata[PageIndex].ReferenceCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    
    if (1 == PageFrameMetadata[PageIndex].ReferenceCount)
    {
        SystemPhysicalMemoryFreePages(&PhysicalAddress);
    }
    else
    {
        PageFrameMetadata[PageIndex].ReferenceCount--;
    }

Cleanup:
    return Status;
}

STATUS API SystemPhysicalMemoryAllocatePool(OUT VOID **Buffer, IN CONST UINT64 Size)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddress = 0;

    Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, (Size + PHYSICAL_MEMORY_PAGE_SIZE - 1) / PHYSICAL_MEMORY_PAGE_SIZE);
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
    return SystemPhysicalMemoryFreePages((UINT64 *)Buffer);
}

static VOID API InsertOrder(UINT64 PageIndex, UINT8 Order)
{
    PAGE_FRAME_METADATA *PageIndexFrameMetadata = &PageFrameMetadata[PageIndex];
    PHYSICAL_MEMORY_ZONE MemoryZone = PhysicalMemoryZoneLow;
    if (PageIndex >= PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = PhysicalMemoryZoneHigh;
    }
    PageIndexFrameMetadata->Order = Order;
    PageIndexFrameMetadata->Next = OrderFreeList[MemoryZone][Order];
    OrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata;
}

static VOID API ProcessFreeRun(UINT64 FirstFreePage, UINT64 PageCount)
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
        if (Order >= HIGHEST_ORDER)
        {
            Order = HIGHEST_ORDER - 1;
        }

        OrderNumberOfBlocks = (1ULL << Order);
        InsertOrder(FirstFreePage, Order);
        FirstFreePage += OrderNumberOfBlocks;
        PageCount -= OrderNumberOfBlocks;
    }
}

static VOID API RemoveFreeBlock(UINT64 PageIndex, UINT8 Order)
{
    PHYSICAL_MEMORY_ZONE MemoryZone = PhysicalMemoryZoneLow;
    if (PageIndex >= PHYSICAL_MEMORY_LOW_ZONE_END_PAGE)
    {
        MemoryZone = PhysicalMemoryZoneHigh;
    }
    PAGE_FRAME_METADATA *PageIndexFrameMetadata = OrderFreeList[MemoryZone][Order];
    if (NULL_PTR == PageIndexFrameMetadata)
    {
        return;
    }

    if (PageIndex == (UINT64)(PageIndexFrameMetadata - PageFrameMetadata))
    {
        OrderFreeList[MemoryZone][Order] = PageIndexFrameMetadata->Next;
        PageIndexFrameMetadata->Next = NULL_PTR;
        return;
    }

    while ((NULL_PTR != PageIndexFrameMetadata->Next) && (PageIndex != (UINT64)(PageIndexFrameMetadata->Next - PageFrameMetadata)))
    {
        PageIndexFrameMetadata = PageIndexFrameMetadata->Next;
    }

    if (NULL_PTR == PageIndexFrameMetadata->Next)
    {
        return;
    }

    PAGE_FRAME_METADATA *RemovedPageFrame = PageIndexFrameMetadata->Next;
    PageIndexFrameMetadata->Next = PageIndexFrameMetadata->Next->Next;
    RemovedPageFrame->Next = NULL_PTR;
    RemovedPageFrame->Order = 0;
    RemovedPageFrame->ReferenceCount = 0;
}

static BOOLEAN IsPageFree(UINT64 PageIndex)
{
    return (PageIndex < TotalNumberOfPages) &&
    (0 == ((PAGE_FRAME_METADATA_RESERVED_FLAG | PAGE_FRAME_METADATA_USED_FLAG) & PageFrameMetadata[PageIndex].Flags)) &&
    (0 == PageFrameMetadata[PageIndex].ReferenceCount);
}

static VOID API MergeFreeBlock(UINT64 PageIndex)
{
    if (FALSE == IsPageFree(PageIndex))
    {
        return;
    }

    PAGE_FRAME_METADATA *PageIndexFrameMetadata = &(PageFrameMetadata[PageIndex]);
    UINT8 CurrentOrder = PageIndexFrameMetadata->Order;
    UINT64 BuddyIndex = PageIndex ^ (1ULL << CurrentOrder);

    while ((CurrentOrder < (HIGHEST_ORDER - 1)) && (IsPageFree(BuddyIndex) && (CurrentOrder == PageFrameMetadata[BuddyIndex].Order)))
    {
        RemoveFreeBlock(BuddyIndex, CurrentOrder);

        PageIndex &= (~(1ULL << CurrentOrder));
        CurrentOrder++;
        BuddyIndex = PageIndex ^ (1ULL << CurrentOrder);
    }

    InsertOrder(PageIndex, CurrentOrder);
}

static STATUS API SystemPhysicalMemoryAllocatePagesFromZone(IN PHYSICAL_MEMORY_ZONE MemoryZone, OUT UINT64 *PhysicalAddress, IN CONST UINT64 PageCount)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddressResult = 0;
    UINT64 PageIndex = 0;
    UINT8 AllocatedOrder = 0;
    UINT8 FoundOrder = 0;
    PAGE_FRAME_METADATA *PageIndexFrameMetadata = NULL_PTR;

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

    if (AllocatedOrder >= HIGHEST_ORDER)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    while ((FoundOrder < HIGHEST_ORDER) && (NULL_PTR == OrderFreeList[MemoryZone][FoundOrder]))
    {
        FoundOrder++;
    }

    if (HIGHEST_ORDER == FoundOrder)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    /* Remove from Order Free List */
    PageIndexFrameMetadata = OrderFreeList[MemoryZone][FoundOrder];
    OrderFreeList[MemoryZone][FoundOrder] = OrderFreeList[MemoryZone][FoundOrder]->Next;
    PageIndexFrameMetadata->Next = NULL_PTR;
    PageIndex = (UINT64)(PageIndexFrameMetadata - PageFrameMetadata);

    /* Add remaning memory back into the Order Free List */
    while (FoundOrder > AllocatedOrder)
    {
        FoundOrder --;
        InsertOrder(PageIndex + (1ULL << FoundOrder), FoundOrder);
    }

    PageIndexFrameMetadata->Flags |= PAGE_FRAME_METADATA_USED_FLAG;
    PageIndexFrameMetadata->Order = AllocatedOrder;
    PageIndexFrameMetadata->ReferenceCount = 1;

    PhysicalAddressResult = PageIndex * PHYSICAL_MEMORY_PAGE_SIZE;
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
