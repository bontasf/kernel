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
#include "utils.h"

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

#define SYSTEM_PCIE_FUNCTION_BYTE_COUNT (1U << SYSTEM_PCIE_FUNCTION_SHIFT)

#define SYSTEM_PCIE_VENDOR_ID_OFFSET            (0x00)
#define SYSTEM_PCIE_COMMAND_OFFSET              (0x04)
#define SYSTEM_PCIE_STATUS_OFFSET               (0x06)
#define SYSTEM_PCIE_CLASS_OFFSET                (0x08)
#define SYSTEM_PCIE_HEADER_TYPE_OFFSET          (0x0E)
#define SYSTEM_PCIE_CAPABILITIES_POINTER_OFFSET (0x34)

#define SYSTEM_PCIE_NO_VENDOR (0xFFFF)

/* Vendor and device share one 32-bit register */
#define SYSTEM_PCIE_VENDOR_ID_MASK  (0x0000FFFF)
#define SYSTEM_PCIE_VENDOR_ID_SHIFT (0)
#define SYSTEM_PCIE_DEVICE_ID_MASK  (0xFFFF0000)
#define SYSTEM_PCIE_DEVICE_ID_SHIFT (16)

/* Class, subclass and programming interface share one with the revision */
#define SYSTEM_PCIE_PROGRAMMING_INTERFACE_MASK  (0x0000FF00)
#define SYSTEM_PCIE_PROGRAMMING_INTERFACE_SHIFT (8)
#define SYSTEM_PCIE_SUBCLASS_CODE_MASK          (0x00FF0000)
#define SYSTEM_PCIE_SUBCLASS_CODE_SHIFT         (16)
#define SYSTEM_PCIE_CLASS_CODE_MASK             (0xFF000000)
#define SYSTEM_PCIE_CLASS_CODE_SHIFT            (24)

#define SYSTEM_PCIE_STATUS_CAPABILITIES_LIST (1U << 4)

#define SYSTEM_PCIE_HEADER_TYPE_MULTI_FUNCTION  (0x80)
#define SYSTEM_PCIE_HEADER_TYPE_LAYOUT_MASK     (0x7F)
#define SYSTEM_PCIE_HEADER_TYPE_LAYOUT_SHIFT    (0)
#define SYSTEM_PCIE_HEADER_TYPE_BRIDGE          (1)

/* The list lies between 0x40 and 0xFF, 4 bytes an entry, so more than 48 is a loop */
#define SYSTEM_PCIE_FIRST_CAPABILITY_OFFSET (0x40)
#define SYSTEM_PCIE_LAST_CAPABILITY_COUNT   (48)
#define SYSTEM_PCIE_CAPABILITY_OFFSET_MASK  (0xFC)

#define SYSTEM_PCIE_CAPABILITY_MSI (0x05)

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

typedef struct _SYSTEM_PCIE_FUNCTION
{
    SYSTEM_PCIE_FUNCTION *Next;
    VIRTUAL_ADDRESS VirtualAddress;
    SYSTEM_PCIE_FUNCTION_INFORMATION Information;
} SYSTEM_PCIE_FUNCTION;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemPcieSegmentRecordCache = NULL_PTR;

static SYSTEM_PCIE_SEGMENT *SystemPcieSegments = NULL_PTR;

static SYSTEM_SLAB_CACHE *SystemPcieFunctionRecordCache = NULL_PTR;

static SYSTEM_PCIE_FUNCTION *SystemPcieFunctions = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPcieFunctionCheck(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_PCIE_FUNCTION *Function);

static STATUS API SystemPcieFunctionCheckAccess
(
    IN CONST CHAR16 *FunctionName,
    IN CONST SYSTEM_PCIE_FUNCTION *Function,
    IN UINT32 Offset,
    IN UINT32 ByteCount
);

static STATUS API SystemPcieEnumerateDevice(IN UINT16 SegmentGroup, IN UINT8 Bus, IN UINT8 Device);

/* E_OK with NewFunction still NULL_PTR: nothing is there */
static STATUS API SystemPcieAddFunction
(
    OUT SYSTEM_PCIE_FUNCTION **NewFunction,
    IN UINT16 SegmentGroup,
    IN UINT8 Bus,
    IN UINT8 Device,
    IN UINT8 FunctionNumber
);

static STATUS API SystemPcieReadInformation(IN OUT SYSTEM_PCIE_FUNCTION *Function);

/* Offset stays 0 when the function has no such capability */
static STATUS API SystemPcieFindCapability(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT8 *Offset, IN UINT8 CapabilityId);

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

    Status = SystemSlabCacheCreate(&SystemPcieFunctionRecordCache, KernelArena, u"PCIF", sizeof(SYSTEM_PCIE_FUNCTION));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the function record cache failed with status %x", Status);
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

STATUS API SystemPcieEnumerate(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_PCIE_SEGMENT *CurrentSegment = NULL_PTR;

    if (NULL_PTR == SystemPcieFunctionRecordCache)
    {
        LOG_ERROR(u"Enumerate: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != SystemPcieFunctions)
    {
        LOG_ERROR(u"Enumerate: the functions are already known");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    CurrentSegment = SystemPcieSegments;
    while ((NULL_PTR != CurrentSegment) && (E_OK == Status))
    {
        for (UINT64 BusIndex = CurrentSegment->FirstBus; (BusIndex <= CurrentSegment->LastBus) && (E_OK == Status); BusIndex ++)
        {
            for (UINT64 DeviceIndex = 0; (DeviceIndex <= SYSTEM_PCIE_LAST_DEVICE) && (E_OK == Status); DeviceIndex ++)
            {
                Status = SystemPcieEnumerateDevice(CurrentSegment->SegmentGroup, (UINT8)BusIndex, (UINT8)DeviceIndex);
                if (E_OK != Status)
                {
                    LOG_ERROR(u"Enumerate: device %x:%x:%x failed with status %x", (UINT64)CurrentSegment->SegmentGroup, BusIndex, DeviceIndex, Status);
                }
            }
        }
        CurrentSegment = CurrentSegment->Next;
    }

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionGetNext(OUT SYSTEM_PCIE_FUNCTION **Next, IN OPTIONAL CONST SYSTEM_PCIE_FUNCTION *Previous)
{
    STATUS Status = E_OK;
    SYSTEM_PCIE_FUNCTION *NextResult = NULL_PTR;

    if (NULL_PTR == SystemPcieFunctionRecordCache)
    {
        LOG_ERROR(u"FunctionGetNext: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Next)
    {
        LOG_ERROR(u"FunctionGetNext: next output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Next)
    {
        LOG_ERROR(u"FunctionGetNext: next output is not NULL on entry: %x", (UINT64)*Next);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Previous)
    {
        Status = SystemPcieFunctionCheck(u"FunctionGetNext", Previous);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }

    if (NULL_PTR == Previous)
    {
        NextResult = SystemPcieFunctions;
    }
    else
    {
        NextResult = Previous->Next;
    }

    if (NULL_PTR == NextResult)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Next = NextResult;

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionGetInformation(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT SYSTEM_PCIE_FUNCTION_INFORMATION *Information)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"FunctionGetInformation: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheck(u"FunctionGetInformation", Function);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Information)
    {
        LOG_ERROR(u"FunctionGetInformation: information output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemoryCopy(Information, &Function->Information, sizeof(*Information));

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionRead16(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT16 *Value, IN UINT32 Offset)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"Read16: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Offset >= SYSTEM_PCIE_FUNCTION_BYTE_COUNT) || (0 != (Offset % sizeof(UINT16))))
    {
        LOG_ERROR(u"Read16: offset %x is outside or not aligned to %u bytes", (UINT64)Offset, (UINT64)sizeof(UINT16));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheckAccess(u"Read16", Function, Offset, sizeof(UINT16));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Value)
    {
        LOG_ERROR(u"Read16: value output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Value = *(CONST volatile UINT16 *)(Function->VirtualAddress + Offset);

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionRead32(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT32 *Value, IN UINT32 Offset)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"Read32: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Offset >= SYSTEM_PCIE_FUNCTION_BYTE_COUNT) || (0 != (Offset % sizeof(UINT32))))
    {
        LOG_ERROR(u"Read32: offset %x is outside or not aligned to %u bytes", (UINT64)Offset, (UINT64)sizeof(UINT32));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheckAccess(u"Read32", Function, Offset, sizeof(UINT32));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Value)
    {
        LOG_ERROR(u"Read32: value output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Value = *(CONST volatile UINT32 *)(Function->VirtualAddress + Offset);

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionWrite16(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT16 Value, IN UINT32 Offset)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"Write16: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Offset >= SYSTEM_PCIE_FUNCTION_BYTE_COUNT) || (0 != (Offset % sizeof(UINT16))))
    {
        LOG_ERROR(u"Write16: offset %x is outside or not aligned to %u bytes", (UINT64)Offset, (UINT64)sizeof(UINT16));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheckAccess(u"Write16", Function, Offset, sizeof(UINT16));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *(volatile UINT16 *)(Function->VirtualAddress + Offset) = Value;

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionWrite32(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT32 Value, IN UINT32 Offset)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"Write32: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Offset >= SYSTEM_PCIE_FUNCTION_BYTE_COUNT) || (0 != (Offset % sizeof(UINT32))))
    {
        LOG_ERROR(u"Write32: offset %x is outside or not aligned to %u bytes", (UINT64)Offset, (UINT64)sizeof(UINT32));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheckAccess(u"Write32", Function, Offset, sizeof(UINT32));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *(volatile UINT32 *)(Function->VirtualAddress + Offset) = Value;

Cleanup:
    return Status;
}

STATUS API SystemPcieFunctionSetCommand(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT16 BitsToSet, IN UINT16 BitsToClear)
{
    STATUS Status = E_OK;
    UINT16 Command = 0;
    UINT16 ReadBack = 0;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"FunctionSetCommand: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheck(u"FunctionSetCommand", Function);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != (BitsToSet & BitsToClear))
    {
        LOG_ERROR(u"FunctionSetCommand: bits %x are to be set and cleared", (UINT64)(BitsToSet & BitsToClear));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Function, &Command, SYSTEM_PCIE_COMMAND_OFFSET);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Command = (UINT16)((Command | BitsToSet) & ~BitsToClear);
    Status = SystemPcieFunctionWrite16(Function, Command, SYSTEM_PCIE_COMMAND_OFFSET);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Function, &ReadBack, SYSTEM_PCIE_COMMAND_OFFSET);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (BitsToSet != (ReadBack & (BitsToSet | BitsToClear)))
    {
        LOG_ERROR(u"FunctionSetCommand: wrote %x, read back %x", (UINT64)Command, (UINT64)ReadBack);
        Status = E_IO_ERROR;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPcieFunctionCheck(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_PCIE_FUNCTION *Function)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"FunctionCheck: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemPcieFunctionRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"%s: function is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemPcieFunctionRecordCache, Function);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a known function", FunctionName, (UINT64)Function);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPcieFunctionCheckAccess
(
    IN CONST CHAR16 *FunctionName,
    IN CONST SYSTEM_PCIE_FUNCTION *Function,
    IN UINT32 Offset,
    IN UINT32 ByteCount
)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == FunctionName) || (NULL_PTR == Function))
    {
        LOG_ERROR(u"FunctionCheckAccess: function name %x or function %x is NULL", (UINT64)FunctionName, (UINT64)Function);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheck(FunctionName, Function);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((sizeof(UINT16) != ByteCount) && (sizeof(UINT32) != ByteCount))
    {
        LOG_ERROR(u"%s: %u bytes is no register width", FunctionName, (UINT64)ByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((Offset >= SYSTEM_PCIE_FUNCTION_BYTE_COUNT) || (0 != (Offset % ByteCount)))
    {
        LOG_ERROR(u"%s: offset %x is outside or not aligned to %u bytes", FunctionName, (UINT64)Offset, (UINT64)ByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPcieEnumerateDevice(IN UINT16 SegmentGroup, IN UINT8 Bus, IN UINT8 Device)
{
    STATUS Status = E_OK;
    UINT64 FunctionNumber = 0;
    UINT64 LastFunctionNumber = 0;
    SYSTEM_PCIE_FUNCTION *NewFunction = NULL_PTR;

    if (Device > SYSTEM_PCIE_LAST_DEVICE)
    {
        LOG_ERROR(u"EnumerateDevice: device %u does not exist", (UINT64)Device);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while ((E_OK == Status) && (FunctionNumber <= LastFunctionNumber))
    {
        NewFunction = NULL_PTR;
        Status = SystemPcieAddFunction(&NewFunction, SegmentGroup, Bus, Device, (UINT8)FunctionNumber);
        if (E_OK == Status)
        {
            if ((0 == FunctionNumber) && (NULL_PTR != NewFunction))
            {
                if (TRUE == NewFunction->Information.IsMultiFunction)
                {
                    LastFunctionNumber = SYSTEM_PCIE_LAST_FUNCTION;
                }
            }
            FunctionNumber = FunctionNumber + 1;
        }
        else
        {
            LOG_ERROR(u"EnumerateDevice: adding function %x:%x:%x.%x failed with status %x", (UINT64)SegmentGroup, (UINT64)Bus, (UINT64)Device, (UINT64)FunctionNumber, Status);
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemPcieAddFunction
(
    OUT SYSTEM_PCIE_FUNCTION **NewFunction,
    IN UINT16 SegmentGroup,
    IN UINT8 Bus,
    IN UINT8 Device,
    IN UINT8 FunctionNumber
)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    VIRTUAL_ADDRESS Address = 0;
    SYSTEM_PCIE_FUNCTION *NewFunctionResult = NULL_PTR;
    SYSTEM_PCIE_FUNCTION **Link = NULL_PTR;

    if (NULL_PTR == NewFunction)
    {
        LOG_ERROR(u"AddFunction: function output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *NewFunction)
    {
        LOG_ERROR(u"AddFunction: function output is not NULL on entry: %x", (UINT64)*NewFunction);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieGetFunctionAddress(&Address, SegmentGroup, Bus, Device, FunctionNumber);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AddFunction: getting the address failed with status %x", Status);
        goto Cleanup;
    }

    if (SYSTEM_PCIE_NO_VENDOR == *(CONST volatile UINT16 *)(Address + SYSTEM_PCIE_VENDOR_ID_OFFSET))
    {
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemPcieFunctionRecordCache, (VOID **)&NewFunctionResult);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AddFunction: allocating the function record failed with status %x", Status);
        goto Cleanup;
    }

    NewFunctionResult->VirtualAddress = Address;
    NewFunctionResult->Information.SegmentGroup = SegmentGroup;
    NewFunctionResult->Information.Bus = Bus;
    NewFunctionResult->Information.Device = Device;
    NewFunctionResult->Information.Function = FunctionNumber;

    Status = SystemPcieReadInformation(NewFunctionResult);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AddFunction: reading the information failed with status %x", Status);
        goto Cleanup;
    }

    Link = &SystemPcieFunctions;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }
    *Link = NewFunctionResult;
    *NewFunction = NewFunctionResult;

    LOG_INFO
    (
        u"Function %x:%x:%x.%x: vendor %x, device %x, class %x %x %x, MSI at %x",
        (UINT64)SegmentGroup,
        (UINT64)Bus,
        (UINT64)Device,
        (UINT64)FunctionNumber,
        (UINT64)NewFunctionResult->Information.VendorId,
        (UINT64)NewFunctionResult->Information.DeviceId,
        (UINT64)NewFunctionResult->Information.ClassCode,
        (UINT64)NewFunctionResult->Information.SubclassCode,
        (UINT64)NewFunctionResult->Information.ProgrammingInterface,
        (UINT64)NewFunctionResult->Information.MsiCapabilityOffset
    );

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NewFunctionResult)
        {
            FreeStatus = SystemSlabFree(SystemPcieFunctionRecordCache, (VOID **)&NewFunctionResult);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"AddFunction: freeing the function record failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

static STATUS API SystemPcieReadInformation(IN OUT SYSTEM_PCIE_FUNCTION *Function)
{
    STATUS Status = E_OK;
    UINT32 VendorDeviceRegister = 0;
    UINT32 ClassSubclassProgrammingInterfaceRegister = 0;
    UINT16 HeaderType = 0;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"ReadInformation: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheck(u"ReadInformation", Function);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead32(Function, &VendorDeviceRegister, SYSTEM_PCIE_VENDOR_ID_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadInformation: reading the vendor and device failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead32(Function, &ClassSubclassProgrammingInterfaceRegister, SYSTEM_PCIE_CLASS_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadInformation: reading the class failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Function, &HeaderType, SYSTEM_PCIE_HEADER_TYPE_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadInformation: reading the header type failed with status %x", Status);
        goto Cleanup;
    }

    Function->Information.VendorId = (UINT16)((VendorDeviceRegister & SYSTEM_PCIE_VENDOR_ID_MASK) >> SYSTEM_PCIE_VENDOR_ID_SHIFT);
    Function->Information.DeviceId = (UINT16)((VendorDeviceRegister & SYSTEM_PCIE_DEVICE_ID_MASK) >> SYSTEM_PCIE_DEVICE_ID_SHIFT);

    Function->Information.ClassCode = (UINT8)((ClassSubclassProgrammingInterfaceRegister & SYSTEM_PCIE_CLASS_CODE_MASK) >> SYSTEM_PCIE_CLASS_CODE_SHIFT);
    Function->Information.SubclassCode = (UINT8)((ClassSubclassProgrammingInterfaceRegister & SYSTEM_PCIE_SUBCLASS_CODE_MASK) >> SYSTEM_PCIE_SUBCLASS_CODE_SHIFT);
    Function->Information.ProgrammingInterface = (UINT8)((ClassSubclassProgrammingInterfaceRegister & SYSTEM_PCIE_PROGRAMMING_INTERFACE_MASK) >> SYSTEM_PCIE_PROGRAMMING_INTERFACE_SHIFT);

    Function->Information.HeaderType = (UINT8)((HeaderType & SYSTEM_PCIE_HEADER_TYPE_LAYOUT_MASK) >> SYSTEM_PCIE_HEADER_TYPE_LAYOUT_SHIFT);
    Function->Information.IsMultiFunction = (0 != (HeaderType & SYSTEM_PCIE_HEADER_TYPE_MULTI_FUNCTION));

    Status = SystemPcieFindCapability(Function, &Function->Information.MsiCapabilityOffset, SYSTEM_PCIE_CAPABILITY_MSI);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadInformation: looking for the MSI capability failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemPcieFindCapability(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT8 *Offset, IN UINT8 CapabilityId)
{
    STATUS Status = E_OK;
    UINT16 StatusRegister = 0;
    UINT16 CapabilitiesPointerOffsetRegister = 0;
    UINT16 CurrentOffset = 0;
    UINT16 CurrentEntry = 0;
    UINT64 EntryCount = 0;

    if (NULL_PTR == Function)
    {
        LOG_ERROR(u"FindCapability: function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPcieFunctionCheck(u"FindCapability", Function);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Offset)
    {
        LOG_ERROR(u"FindCapability: offset output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Offset = 0;
    if (Function->Information.HeaderType > SYSTEM_PCIE_HEADER_TYPE_BRIDGE)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Function, &StatusRegister, SYSTEM_PCIE_STATUS_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FindCapability: reading the status register failed with status %x", Status);
        goto Cleanup;
    }

    if (0 == (StatusRegister & SYSTEM_PCIE_STATUS_CAPABILITIES_LIST))
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Function, &CapabilitiesPointerOffsetRegister, SYSTEM_PCIE_CAPABILITIES_POINTER_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FindCapability: reading the capabilities pointer failed with status %x", Status);
        goto Cleanup;
    }

    CurrentOffset = CapabilitiesPointerOffsetRegister & SYSTEM_PCIE_CAPABILITY_OFFSET_MASK;
    while ((E_OK == Status) && (0 == *Offset) && (CurrentOffset >= SYSTEM_PCIE_FIRST_CAPABILITY_OFFSET) && (EntryCount < SYSTEM_PCIE_LAST_CAPABILITY_COUNT))
    {
        Status = SystemPcieFunctionRead16(Function, &CurrentEntry, CurrentOffset);
        if (E_OK == Status)
        {
            if (CapabilityId == (CurrentEntry & 0xFF))
            {
                *Offset = CurrentOffset;
            }

            CurrentOffset = (CurrentEntry >> 8) & SYSTEM_PCIE_CAPABILITY_OFFSET_MASK;
            EntryCount = EntryCount + 1;
        }
        else
        {
            LOG_ERROR(u"FindCapability: reading the entry at %x failed with status %x", (UINT64)CurrentOffset, Status);
        }
    }

Cleanup:
    return Status;
}
