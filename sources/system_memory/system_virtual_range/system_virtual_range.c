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

#include "system_virtual_range.h"

#include "system_memory_types.h"
#include "system_slab.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_VIRTUAL_RANGE"

#define SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT   (1ULL)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_VIRTUAL_RANGE SYSTEM_VIRTUAL_RANGE;

typedef struct _SYSTEM_VIRTUAL_RANGE
{
    SYSTEM_VIRTUAL_RANGE *Next;
    SYSTEM_VIRTUAL_RANGE *Previous;
    VIRTUAL_ADDRESS Address;
    UINT64 PageCount;
    BOOLEAN IsLive;
} SYSTEM_VIRTUAL_RANGE;

typedef struct _SYSTEM_VIRTUAL_RANGE_REGION
{
    SYSTEM_VIRTUAL_RANGE_REGION *Next;
    VIRTUAL_ADDRESS BaseAddress;
    UINT64 PageCount;
    SYSTEM_VIRTUAL_RANGE *Ranges;
    UINT64 LiveCount;
    UINT64 LockReserved;
} SYSTEM_VIRTUAL_RANGE_REGION;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemVirtualRangeRecordCache = NULL_PTR;

static SYSTEM_SLAB_CACHE *SystemVirtualRangeRegionCache = NULL_PTR;

static SYSTEM_VIRTUAL_RANGE_REGION *SystemVirtualRangeRegions = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemVirtualRangeCheckRegion(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_VIRTUAL_RANGE_REGION *Region);

static STATUS API SystemVirtualRangeFindLive
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT SYSTEM_VIRTUAL_RANGE **Range
);

static STATUS API SystemVirtualRangeFindFree
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    OUT SYSTEM_VIRTUAL_RANGE **Range,
    IN UINT64 PageCount
);

static STATUS API SystemVirtualRangeSplit
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN SYSTEM_VIRTUAL_RANGE *Range,
    OUT SYSTEM_VIRTUAL_RANGE **Live,
    IN UINT64 PageCount
);

static STATUS API SystemVirtualRangeMerge(IN SYSTEM_VIRTUAL_RANGE_REGION *Region, IN SYSTEM_VIRTUAL_RANGE *Range);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualRangeInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *Arena = NULL_PTR;

    if ((NULL_PTR != SystemVirtualRangeRecordCache) || (NULL_PTR != SystemVirtualRangeRegionCache))
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&Arena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemVirtualRangeRecordCache, Arena, u"VRNG", sizeof(SYSTEM_VIRTUAL_RANGE));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the range record cache failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemVirtualRangeRegionCache, Arena, u"VREG", sizeof(SYSTEM_VIRTUAL_RANGE_REGION));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the region record cache failed with status %x", Status);
        (VOID) SystemSlabCacheDestroy(&SystemVirtualRangeRecordCache);
        goto Cleanup;
    }

    SystemVirtualRangeRegions = NULL_PTR;

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeRegionCreate
(
    OUT SYSTEM_VIRTUAL_RANGE_REGION **Region,
    IN VIRTUAL_ADDRESS BaseAddress,
    IN UINT64 PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE_REGION *CurrentRegion = NULL_PTR;
    UINT64 NewRegionLastAddress = 0;
    UINT64 CurrentRegionLastAddress = 0;
    SYSTEM_VIRTUAL_RANGE_REGION *OverlappingRegion = NULL_PTR;
    VOID *NewRegionObject = NULL_PTR;
    VOID *NewRangeObject = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE_REGION *NewRegion = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *NewRange = NULL_PTR;

    if ((NULL_PTR == SystemVirtualRangeRecordCache) || (NULL_PTR == SystemVirtualRangeRegionCache))
    {
        LOG_ERROR(u"RegionCreate: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"RegionCreate: region output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Region)
    {
        LOG_ERROR(u"RegionCreate: region output is not NULL on entry: %x", (UINT64)*Region);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((BaseAddress < SYSTEM_MEMORY_HIGHER_HALF_START) || (0 != (BaseAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"RegionCreate: base address %x is not a page-aligned kernel-half address", BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageCount <= SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT)
    {
        LOG_ERROR(u"RegionCreate: %u pages leave no room for a range behind its guard page", PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (PageCount > (((0xFFFFFFFFFFFFFFFFULL - BaseAddress) / SYSTEM_MEMORY_PAGE_SIZE) + 1ULL))
    {
        LOG_ERROR(u"RegionCreate: %u pages from %x pass the end of the address space", PageCount, BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    NewRegionLastAddress = BaseAddress + ((PageCount - 1) * SYSTEM_MEMORY_PAGE_SIZE);
    CurrentRegion = SystemVirtualRangeRegions;
    while ((NULL_PTR != CurrentRegion) && (NULL_PTR == OverlappingRegion))
    {
        CurrentRegionLastAddress = CurrentRegion->BaseAddress + ((CurrentRegion->PageCount - 1) * SYSTEM_MEMORY_PAGE_SIZE);
        if ((BaseAddress <= CurrentRegionLastAddress) && (CurrentRegion->BaseAddress <= NewRegionLastAddress))
        {
            OverlappingRegion = CurrentRegion;
        }

        CurrentRegion = CurrentRegion->Next;
    }

    if (NULL_PTR != OverlappingRegion)
    {
        LOG_ERROR(u"RegionCreate: %x + %u pages overlaps region %x at %x", BaseAddress, PageCount, (UINT64)OverlappingRegion, OverlappingRegion->BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemVirtualRangeRegionCache, &NewRegionObject);
    if (E_OK != Status)
    {
        LOG_ERROR(u"RegionCreate: taking a region record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemVirtualRangeRecordCache, &NewRangeObject);
    if (E_OK != Status)
    {
        LOG_ERROR(u"RegionCreate: taking a range record failed with status %x", Status);
        (VOID) SystemSlabFree(SystemVirtualRangeRegionCache, &NewRegionObject);
        goto Cleanup;
    }

    NewRegion = (SYSTEM_VIRTUAL_RANGE_REGION *)NewRegionObject;
    NewRange = (SYSTEM_VIRTUAL_RANGE *)NewRangeObject;

    NewRange->Address = BaseAddress;
    NewRange->PageCount = PageCount;
    NewRange->IsLive = FALSE;

    NewRegion->BaseAddress = BaseAddress;
    NewRegion->PageCount = PageCount;
    NewRegion->Ranges = NewRange;
    NewRegion->LiveCount = 0;

    NewRegion->Next = SystemVirtualRangeRegions;
    SystemVirtualRangeRegions = NewRegion;
    *Region = NewRegion;

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeRegionDestroy(IN OUT SYSTEM_VIRTUAL_RANGE_REGION **Region)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    VOID *OnlyRangeObject = NULL_PTR;
    VOID *RegionObject = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *OnlyRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE_REGION *PreviousRegion = NULL_PTR;

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"RegionDestroy: region pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeCheckRegion(u"RegionDestroy", *Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != (*Region)->LiveCount)
    {
        LOG_ERROR(u"RegionDestroy: region %x still has %u ranges in use", (UINT64)*Region, (*Region)->LiveCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    OnlyRange = (*Region)->Ranges;
    if ((NULL_PTR == OnlyRange) || (NULL_PTR != OnlyRange->Next) || (TRUE == OnlyRange->IsLive) ||
        (OnlyRange->Address != (*Region)->BaseAddress) || (OnlyRange->PageCount != (*Region)->PageCount))
    {
        LOG_ERROR(u"RegionDestroy: region %x has no live range, but its records are not one free stretch", (UINT64)*Region);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (SystemVirtualRangeRegions == *Region)
    {
        SystemVirtualRangeRegions = SystemVirtualRangeRegions->Next;
    }
    else
    {
        PreviousRegion = SystemVirtualRangeRegions;
        while (PreviousRegion->Next != *Region)
        {
            PreviousRegion = PreviousRegion->Next;
        }

        PreviousRegion->Next = (*Region)->Next;
    }

    OnlyRangeObject = (VOID *)OnlyRange;
    RegionObject = (VOID *)*Region;

    FreeStatus = SystemSlabFree(SystemVirtualRangeRecordCache, &OnlyRangeObject);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"RegionDestroy: giving back the free range record %x failed with status %x", (UINT64)OnlyRange, FreeStatus);
        Status = E_NOT_OK;
    }

    FreeStatus = SystemSlabFree(SystemVirtualRangeRegionCache, &RegionObject);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"RegionDestroy: giving back the region record %x failed with status %x", (UINT64)*Region, FreeStatus);
        Status = E_NOT_OK;
    }

    *Region = NULL_PTR;

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeAllocate
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    OUT VIRTUAL_ADDRESS *Address,
    IN UINT64 PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *LiveRange = NULL_PTR;

    Status = SystemVirtualRangeCheckRegion(u"Allocate", Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Address)
    {
        LOG_ERROR(u"Allocate: address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *Address)
    {
        LOG_ERROR(u"Allocate: address output is not 0 on entry: %x", *Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageCount) || (PageCount > (Region->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT)))
    {
        LOG_ERROR(u"Allocate: page count %u is 0 or does not fit region %x of %u pages", PageCount, (UINT64)Region, Region->PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindFree(Region, &FoundRange, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualRangeSplit(Region, FoundRange, &LiveRange, PageCount);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *Address = LiveRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE);

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeFree(IN SYSTEM_VIRTUAL_RANGE_REGION *Region, IN OUT VIRTUAL_ADDRESS *Address)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;

    Status = SystemVirtualRangeCheckRegion(u"Free", Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Address)
    {
        LOG_ERROR(u"Free: address pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == *Address) || (0 != (*Address % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"Free: address %x is 0 or not page aligned", *Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindLive(Region, *Address, &FoundRange);
    if (E_NOT_FOUND == Status)
    {
        LOG_ERROR(u"Free: %x is not the start of a live range in region %x", *Address, (UINT64)Region);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        goto Cleanup;
    }

    FoundRange->IsLive = FALSE;
    Region->LiveCount = Region->LiveCount - 1;
    *Address = 0;

    Status = SystemVirtualRangeMerge(Region, FoundRange);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Free: the range is free, but merging its record %x reported status %x", (UINT64)FoundRange, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeGetPageCount
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT UINT64 *PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;

    Status = SystemVirtualRangeCheckRegion(u"GetPageCount", Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == PageCount)
    {
        LOG_ERROR(u"GetPageCount: page count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PageCount)
    {
        LOG_ERROR(u"GetPageCount: page count output is not 0 on entry: %u", *PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == Address) || (0 != (Address % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    Status = SystemVirtualRangeFindLive(Region, Address, &FoundRange);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"GetPageCount: looking up %x in region %x failed with status %x", Address, (UINT64)Region, Status);
        goto Cleanup;
    }

    *PageCount = FoundRange->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT;

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeFindContaining
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT VIRTUAL_ADDRESS *RangeAddress,
    OUT UINT64 *PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *CurrentRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;
    VIRTUAL_ADDRESS CurrentStartAddress = 0;
    UINT64 CurrentPageCount = 0;

    Status = SystemVirtualRangeCheckRegion(u"FindContaining", Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 == Address)
    {
        LOG_ERROR(u"FindContaining: address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == RangeAddress)
    {
        LOG_ERROR(u"FindContaining: range address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *RangeAddress)
    {
        LOG_ERROR(u"FindContaining: range address output is not 0 on entry: %x", *RangeAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PageCount)
    {
        LOG_ERROR(u"FindContaining: page count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PageCount)
    {
        LOG_ERROR(u"FindContaining: page count output is not 0 on entry: %u", *PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentRange = Region->Ranges;
    while ((NULL_PTR != CurrentRange) && (NULL_PTR == FoundRange))
    {
        if (TRUE == CurrentRange->IsLive)
        {
            CurrentStartAddress = CurrentRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE);
            CurrentPageCount = CurrentRange->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT;
            if ((CurrentStartAddress <= Address) && ((Address - CurrentStartAddress) < (CurrentPageCount * SYSTEM_MEMORY_PAGE_SIZE)))
            {
                FoundRange = CurrentRange;
            }
        }
        CurrentRange = CurrentRange->Next;
    }

    if (NULL_PTR == FoundRange)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *RangeAddress = FoundRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE);
    *PageCount = FoundRange->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT;

Cleanup:
    return Status;
}

STATUS API SystemVirtualRangeFindNextLive
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS PreviousAddress,
    OUT VIRTUAL_ADDRESS *Address,
    OUT UINT64 *PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *CurrentRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;

    Status = SystemVirtualRangeCheckRegion(u"FindNextLive", Region);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Address)
    {
        LOG_ERROR(u"FindNextLive: address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *Address)
    {
        LOG_ERROR(u"FindNextLive: address output is not 0 on entry: %x", *Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PageCount)
    {
        LOG_ERROR(u"FindNextLive: page count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PageCount)
    {
        LOG_ERROR(u"FindNextLive: page count output is not 0 on entry: %u", *PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentRange = Region->Ranges;
    while ((NULL_PTR != CurrentRange) && (NULL_PTR == FoundRange))
    {
        if ((TRUE == CurrentRange->IsLive) && ((CurrentRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE)) > PreviousAddress))
        {
            FoundRange = CurrentRange;
        }
        CurrentRange = CurrentRange->Next;
    }

    if (NULL_PTR == FoundRange)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Address = FoundRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE);
    *PageCount = FoundRange->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemVirtualRangeCheckRegion(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_VIRTUAL_RANGE_REGION *Region)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE_REGION *CurrentRegion = NULL_PTR;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckRegion: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == SystemVirtualRangeRecordCache) || (NULL_PTR == SystemVirtualRangeRegionCache))
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"%s: region is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentRegion = SystemVirtualRangeRegions;
    while ((NULL_PTR != CurrentRegion) && (CurrentRegion != Region))
    {
        CurrentRegion = CurrentRegion->Next;
    }

    if (NULL_PTR == CurrentRegion)
    {
        LOG_ERROR(u"%s: %x is not a live region", FunctionName, (UINT64)Region);
        Status = E_INVALID_PARAMETER;
    }

Cleanup:
    return Status;
}

static STATUS API SystemVirtualRangeFindLive
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT SYSTEM_VIRTUAL_RANGE **Range
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *CurrentRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"FindLive: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Address)
    {
        LOG_ERROR(u"FindLive: address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Range)
    {
        LOG_ERROR(u"FindLive: range output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Range)
    {
        LOG_ERROR(u"FindLive: range output is not NULL on entry: %x", (UINT64)*Range);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentRange = Region->Ranges;
    while ((NULL_PTR != CurrentRange) && (NULL_PTR == FoundRange))
    {
        if ((TRUE == CurrentRange->IsLive) &&
            ((CurrentRange->Address + (SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT * SYSTEM_MEMORY_PAGE_SIZE)) == Address))
        {
            FoundRange = CurrentRange;
        }

        CurrentRange = CurrentRange->Next;
    }

    if (NULL_PTR == FoundRange)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Range = FoundRange;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualRangeFindFree
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    OUT SYSTEM_VIRTUAL_RANGE **Range,
    IN UINT64 PageCount
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_RANGE *CurrentRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *FoundRange = NULL_PTR;

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"FindFree: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Range)
    {
        LOG_ERROR(u"FindFree: range output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Range)
    {
        LOG_ERROR(u"FindFree: range output is not NULL on entry: %x", (UINT64)*Range);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        LOG_ERROR(u"FindFree: page count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentRange = Region->Ranges;
    while ((NULL_PTR != CurrentRange) && (NULL_PTR == FoundRange))
    {
        if ((FALSE == CurrentRange->IsLive) &&
            (CurrentRange->PageCount >= SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT) &&
            ((CurrentRange->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT) >= PageCount))
        {
            FoundRange = CurrentRange;
        }

        CurrentRange = CurrentRange->Next;
    }

    if (NULL_PTR == FoundRange)
    {
        LOG_ERROR(u"FindFree: no free stretch of %u pages and a guard page in region %x", PageCount, (UINT64)Region);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    *Range = FoundRange;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualRangeSplit
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN SYSTEM_VIRTUAL_RANGE *Range,
    OUT SYSTEM_VIRTUAL_RANGE **Live,
    IN UINT64 PageCount
)
{
    STATUS Status = E_OK;
    UINT64 NeededPages = 0;
    VOID *NewRangeObject = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *NewRange = NULL_PTR;

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"Split: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Range)
    {
        LOG_ERROR(u"Split: range is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (TRUE == Range->IsLive)
    {
        LOG_ERROR(u"Split: range %x is live", (UINT64)Range);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Live)
    {
        LOG_ERROR(u"Split: live output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Live)
    {
        LOG_ERROR(u"Split: live output is not NULL on entry: %x", (UINT64)*Live);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == PageCount) || (PageCount > (Range->PageCount - SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT)))
    {
        LOG_ERROR(u"Split: page count %u is 0 or does not fit range %x of %u pages", PageCount, (UINT64)Range, Range->PageCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    NeededPages = PageCount + SYSTEM_VIRTUAL_RANGE_GUARD_PAGE_COUNT;
    if (NeededPages == Range->PageCount)
    {
        Range->IsLive = TRUE;
    }
    else
    {
        Status = SystemSlabAllocate(SystemVirtualRangeRecordCache, &NewRangeObject);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Split: taking a record for the rest of range %x failed with status %x", (UINT64)Range, Status);
            goto Cleanup;
        }

        NewRange = (SYSTEM_VIRTUAL_RANGE *)NewRangeObject;
        NewRange->Address = Range->Address + (NeededPages * SYSTEM_MEMORY_PAGE_SIZE);
        NewRange->PageCount = Range->PageCount - NeededPages;
        NewRange->IsLive = FALSE;

        NewRange->Previous = Range;
        NewRange->Next = Range->Next;
        if (NULL_PTR != Range->Next)
        {
            Range->Next->Previous = NewRange;
        }
        Range->Next = NewRange;

        Range->PageCount = NeededPages;
        Range->IsLive = TRUE;
    }

    Region->LiveCount = Region->LiveCount + 1;
    *Live = Range;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualRangeMerge(IN SYSTEM_VIRTUAL_RANGE_REGION *Region, IN SYSTEM_VIRTUAL_RANGE *Range)
{
    STATUS Status = E_OK;
    STATUS FreeNextRangeStatus = E_OK;
    STATUS FreeRangeStatus = E_OK;
    SYSTEM_VIRTUAL_RANGE *NextRange = NULL_PTR;
    SYSTEM_VIRTUAL_RANGE *PreviousRange = NULL_PTR;
    VOID *RangeObject = NULL_PTR;

    if (NULL_PTR == Region)
    {
        LOG_ERROR(u"Merge: region is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Range)
    {
        LOG_ERROR(u"Merge: range is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (TRUE == Range->IsLive)
    {
        LOG_ERROR(u"Merge: range %x is live", (UINT64)Range);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Range->Previous)
    {
        if ((Range->Previous->Address + (Range->Previous->PageCount * SYSTEM_MEMORY_PAGE_SIZE)) != Range->Address)
        {
            LOG_ERROR(u"Merge: range %x and the previous %x do not touch", (UINT64)Range, (UINT64)Range->Previous);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    if (NULL_PTR != Range->Next)
    {
        if ((Range->Address + (Range->PageCount * SYSTEM_MEMORY_PAGE_SIZE)) != Range->Next->Address)
        {
            LOG_ERROR(u"Merge: range %x and the next %x do not touch", (UINT64)Range, (UINT64)Range->Next);
            Status = E_NOT_OK;
            goto Cleanup;
        }
    }

    NextRange = Range->Next;
    if ((NULL_PTR != NextRange) && (FALSE == NextRange->IsLive))
    {
        Range->PageCount = Range->PageCount + NextRange->PageCount;
        if (NULL_PTR != NextRange->Next)
        {
            NextRange->Next->Previous = Range;
        }
        Range->Next = NextRange->Next;

        NextRange->Next = NULL_PTR;
        NextRange->Previous = NULL_PTR;
        RangeObject = (VOID *)NextRange;
        FreeNextRangeStatus = SystemSlabFree(SystemVirtualRangeRecordCache, &RangeObject);
    }

    PreviousRange = Range->Previous;
    if ((NULL_PTR != PreviousRange) && (FALSE == PreviousRange->IsLive))
    {
        PreviousRange->PageCount = PreviousRange->PageCount + Range->PageCount;
        PreviousRange->Next = Range->Next;
        if (NULL_PTR != Range->Next)
        {
            Range->Next->Previous = PreviousRange;
        }

        Range->Next = NULL_PTR;
        Range->Previous = NULL_PTR;
        RangeObject = (VOID *)Range;
        FreeRangeStatus = SystemSlabFree(SystemVirtualRangeRecordCache, &RangeObject);
    }

    if ((E_OK != FreeNextRangeStatus) || (E_OK != FreeRangeStatus))
    {
        LOG_ERROR(u"Merge: the ranges are merged, but giving a record back failed: next %x, range %x", FreeNextRangeStatus, FreeRangeStatus);
        Status = E_NOT_OK;
        goto Cleanup;
    }

Cleanup:
    return Status;
}
