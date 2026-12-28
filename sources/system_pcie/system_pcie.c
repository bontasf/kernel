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

#include "system_pcie.h"

#include "status.h"
#include "system_slab.h"
#include "system_device_memory.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_PCIE"

/* A function has 4 KiB of configuration space, a device 8 functions, a bus 32 devices */
#define SYSTEM_PCIE_FUNCTION_SHIFT   (12)
#define SYSTEM_PCIE_DEVICE_SHIFT     (15)
#define SYSTEM_PCIE_BUS_SHIFT        (20)

#define SYSTEM_PCIE_LAST_FUNCTION    (7)
#define SYSTEM_PCIE_LAST_DEVICE      (31)

#define SYSTEM_PCIE_BUS_BYTE_COUNT   (1ULL << SYSTEM_PCIE_BUS_SHIFT)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_PCIE_SEGMENT SYSTEM_PCIE_SEGMENT;

typedef struct _SYSTEM_PCIE_SEGMENT
{
    SYSTEM_PCIE_SEGMENT *Next;
    UINT16 SegmentGroup;
    UINT8 FirstBus;
    UINT8 LastBus;

    /* Of FirstBus, not of bus 0 */
    VIRTUAL_ADDRESS VirtualAddress;
} SYSTEM_PCIE_SEGMENT;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemPcieSegmentRecordCache = NULL_PTR;

static SYSTEM_PCIE_SEGMENT *SystemPcieSegments = NULL_PTR;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPcieInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemPcieSegmentRecordCache)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&KernelArena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemPcieSegmentRecordCache, KernelArena, u"PCIS", sizeof(SYSTEM_PCIE_SEGMENT));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the segment record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemPcieSegmentAdd(IN PHYSICAL_ADDRESS BaseAddress, IN UINT16 SegmentGroup, IN UINT8 FirstBus, IN UINT8 LastBus)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_PCIE_SEGMENT *CurrentSegment = NULL_PTR;
    SYSTEM_PCIE_SEGMENT *NewSegment = NULL_PTR;

    if (NULL_PTR == SystemPcieSegmentRecordCache)
    {
        LOG_ERROR(u"SegmentAdd: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((0 == BaseAddress) || (0 != (BaseAddress % SYSTEM_PCIE_BUS_BYTE_COUNT)))
    {
        LOG_ERROR(u"SegmentAdd: base address %x is 0 or not aligned to 1 MiB", BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (BaseAddress > (0xFFFFFFFFFFFFFFFFULL - (((UINT64)LastBus + 1) << SYSTEM_PCIE_BUS_SHIFT)))
    {
        LOG_ERROR(u"SegmentAdd: bus %u from %x runs past the top of the address space", (UINT64)LastBus, BaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (FirstBus > LastBus)
    {
        LOG_ERROR(u"SegmentAdd: first bus %u lies after last bus %u", (UINT64)FirstBus, (UINT64)LastBus);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentSegment = SystemPcieSegments;
    while ((NULL_PTR != CurrentSegment) && (E_OK == Status))
    {
        if ((SegmentGroup == CurrentSegment->SegmentGroup) && (FirstBus <= CurrentSegment->LastBus) && (LastBus >= CurrentSegment->FirstBus))
        {
            LOG_ERROR(u"SegmentAdd: segment %u already has buses %u to %u, buses %u to %u are refused", (UINT64)SegmentGroup, (UINT64)CurrentSegment->FirstBus, (UINT64)CurrentSegment->LastBus, (UINT64)FirstBus, (UINT64)LastBus);
            Status = E_INVALID_PARAMETER;
        }
        CurrentSegment = CurrentSegment->Next;
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemPcieSegmentRecordCache, (VOID **)&NewSegment);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SegmentAdd: allocating the segment record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDeviceMemoryMap
    (
        &NewSegment->VirtualAddress,
        BaseAddress + ((UINT64)FirstBus << SYSTEM_PCIE_BUS_SHIFT),
        ((UINT64)LastBus - FirstBus + 1) * SYSTEM_PCIE_BUS_BYTE_COUNT,
        MemoryCacheUncacheable
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"SegmentAdd: mapping %u buses of segment %u failed with status %x", ((UINT64)LastBus - FirstBus + 1), (UINT64)SegmentGroup, Status);
        goto Cleanup;
    }

    NewSegment->SegmentGroup = SegmentGroup;
    NewSegment->FirstBus = FirstBus;
    NewSegment->LastBus = LastBus;

    NewSegment->Next = SystemPcieSegments;
    SystemPcieSegments = NewSegment;

    LOG_INFO(u"Segment %u: buses %u to %u, base address %x, mapped at %x", (UINT64)SegmentGroup, (UINT64)FirstBus, (UINT64)LastBus, BaseAddress, NewSegment->VirtualAddress);

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NewSegment)
        {
            FreeStatus = SystemSlabFree(SystemPcieSegmentRecordCache, (VOID **)&NewSegment);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"SegmentAdd: freeing the segment record failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

STATUS API SystemPcieGetFunctionAddress(OUT VIRTUAL_ADDRESS *Address, IN UINT16 SegmentGroup, IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function)
{
    STATUS Status = E_OK;
    SYSTEM_PCIE_SEGMENT *CurrentSegment = NULL_PTR;
    SYSTEM_PCIE_SEGMENT *FoundSegment = NULL_PTR;

    if (NULL_PTR == SystemPcieSegmentRecordCache)
    {
        LOG_ERROR(u"GetFunctionAddress: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Address)
    {
        LOG_ERROR(u"GetFunctionAddress: address output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *Address)
    {
        LOG_ERROR(u"GetFunctionAddress: address output is not 0 on entry: %x", *Address);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Device > SYSTEM_PCIE_LAST_DEVICE) || (Function > SYSTEM_PCIE_LAST_FUNCTION))
    {
        LOG_ERROR(u"GetFunctionAddress: device %u or function %u does not exist", (UINT64)Device, (UINT64)Function);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentSegment = SystemPcieSegments;
    while ((NULL_PTR != CurrentSegment) && (NULL_PTR == FoundSegment))
    {
        if ((SegmentGroup == CurrentSegment->SegmentGroup) && (Bus >= CurrentSegment->FirstBus) && (Bus <= CurrentSegment->LastBus))
        {
            FoundSegment = CurrentSegment;
        }
        CurrentSegment = CurrentSegment->Next;
    }

    if (NULL_PTR == FoundSegment)
    {
        LOG_ERROR(u"GetFunctionAddress: no configuration space for bus %u of segment %u", (UINT64)Bus, (UINT64)SegmentGroup);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Address = FoundSegment->VirtualAddress +
               (((UINT64)Bus - FoundSegment->FirstBus) << SYSTEM_PCIE_BUS_SHIFT) +
               ((UINT64)Device << SYSTEM_PCIE_DEVICE_SHIFT) +
               ((UINT64)Function << SYSTEM_PCIE_FUNCTION_SHIFT);

Cleanup:
    return Status;
}
