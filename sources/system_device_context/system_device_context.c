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

#include "system_device_context.h"

#include "status.h"
#include "system_slab.h"
#include "system_device_memory.h"
#include "system_dma_region.h"
#include "system_log.h"
#include "utils.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DEVICE_CONTEXT"

#define SYSTEM_DEVICE_CONTEXT_BASE_ADDRESS_REGISTER_BYTE_COUNT (4)

#define SYSTEM_DEVICE_CONTEXT_COMMAND_OFFSET                (0x04)
#define SYSTEM_DEVICE_CONTEXT_BASE_ADDRESS_REGISTER_OFFSET  (0x10)
#define SYSTEM_DEVICE_CONTEXT_INTERRUPT_OFFSET              (0x3C)

#define SYSTEM_DEVICE_CONTEXT_COMMAND_IO                (1U << 0)
#define SYSTEM_DEVICE_CONTEXT_COMMAND_MEMORY            (1U << 1)
#define SYSTEM_DEVICE_CONTEXT_COMMAND_BUS_MASTER        (1U << 2)
#define SYSTEM_DEVICE_CONTEXT_COMMAND_INTERRUPT_DISABLE (1U << 10)

/* Given back when the context ends; bus mastering is not, the firmware's buffers are long gone */
#define SYSTEM_DEVICE_CONTEXT_COMMAND_RESTORED \
    (SYSTEM_DEVICE_CONTEXT_COMMAND_IO | SYSTEM_DEVICE_CONTEXT_COMMAND_MEMORY | SYSTEM_DEVICE_CONTEXT_COMMAND_INTERRUPT_DISABLE)

#define SYSTEM_DEVICE_CONTEXT_INTERRUPT_PIN_MASK    (0xFF00)
#define SYSTEM_DEVICE_CONTEXT_INTERRUPT_PIN_SHIFT   (8)

#define SYSTEM_DEVICE_CONTEXT_REGISTER_IO           (1U << 0)
#define SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_MASK    (0x00000006)
#define SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_SHIFT   (1)
#define SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_64_BIT  (2)
#define SYSTEM_DEVICE_CONTEXT_REGISTER_ADDRESS_MASK (0xFFFFFFFFFFFFFFF0ULL)
#define SYSTEM_DEVICE_CONTEXT_REGISTER_HIGH_MASK    (0xFFFFFFFF00000000ULL)

/* Written to a register to ask for its size */
#define SYSTEM_DEVICE_CONTEXT_REGISTER_ALL_ONES_MASK (0xFFFFFFFF)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DEVICE_CONTEXT
{
    SYSTEM_DEVICE_CONTEXT *Next;
    SYSTEM_PCIE_FUNCTION *Function;

    /* As the firmware left it */
    UINT16 SavedCommand;

    SYSTEM_DEVICE_CONTEXT_INFORMATION Information;
    SYSTEM_DMA_REGION *SharedRegion;
} SYSTEM_DEVICE_CONTEXT;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemDeviceContextRecordCache = NULL_PTR;

static SYSTEM_DEVICE_CONTEXT *SystemDeviceContexts = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDeviceContextCheck(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_DEVICE_CONTEXT *Device);

/* Bus mastering, decoding and interrupts off */
static STATUS API SystemDeviceContextQuiesce(IN SYSTEM_DEVICE_CONTEXT *Device);

static STATUS API SystemDeviceContextMapRegisters(IN OUT SYSTEM_DEVICE_CONTEXT *Device);

/* ByteCount stays 0 when there is no memory behind the register; only with decoding off */
static STATUS API SystemDeviceContextReadRegister
(
    IN SYSTEM_DEVICE_CONTEXT *Device,
    OUT PHYSICAL_ADDRESS *PhysicalAddress,
    OUT UINT64 *ByteCount,
    OUT UINT32 *RegisterCount,
    IN UINT32 Index
);

/* Writes ones, reads them back, puts the original value back */
static STATUS API SystemDeviceContextSizeRegister(IN SYSTEM_DEVICE_CONTEXT *Device, OUT UINT32 *Original, OUT UINT32 *SizeMask, IN UINT32 Index);

static STATUS API SystemDeviceContextCreateShared(IN OUT SYSTEM_DEVICE_CONTEXT *Device, IN UINT64 ByteCount);

/* Undoes whatever part of the context exists, but not the record */
static STATUS API SystemDeviceContextRelease(IN OUT SYSTEM_DEVICE_CONTEXT *Device);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDeviceContextInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemDeviceContextRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemDeviceContextRecordCache, KernelArena, u"DEVC", sizeof(SYSTEM_DEVICE_CONTEXT));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDeviceContextCreate(OUT SYSTEM_DEVICE_CONTEXT **Device, IN SYSTEM_PCIE_FUNCTION *Function, IN UINT64 SharedRegionByteCount)
{
    STATUS Status = E_OK;
    STATUS UndoStatus = E_OK;
    SYSTEM_PCIE_FUNCTION_INFORMATION FunctionInformation;
    SYSTEM_DEVICE_CONTEXT *CurrentDevice = NULL_PTR;
    SYSTEM_DEVICE_CONTEXT *NewDevice = NULL_PTR;

    if (NULL_PTR == SystemDeviceContextRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Device) || (NULL_PTR == Function))
    {
        LOG_ERROR(u"Create: device output or function is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Device)
    {
        LOG_ERROR(u"Create: device output is not NULL on entry: %x", (UINT64)*Device);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&FunctionInformation, 0, sizeof(FunctionInformation));
    Status = SystemPcieFunctionGetInformation(Function, &FunctionInformation);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: reading the function failed with status %x", Status);
        goto Cleanup;
    }

    /* A bridge has two base address registers, and no driver takes one */
    if (0 != FunctionInformation.HeaderType)
    {
        LOG_ERROR(u"Create: header type %u is no device", (UINT64)FunctionInformation.HeaderType);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    CurrentDevice = SystemDeviceContexts;
    while ((E_OK == Status) && (NULL_PTR != CurrentDevice))
    {
        if (Function == CurrentDevice->Function)
        {
            LOG_ERROR(u"Create: function %x already belongs to device %x", (UINT64)Function, (UINT64)CurrentDevice);
            Status = E_BUSY;
        }
        CurrentDevice = CurrentDevice->Next;
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemDeviceContextRecordCache, (VOID **)&NewDevice);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the record failed with status %x", Status);
        goto Cleanup;
    }

    NewDevice->Function = Function;

    Status = SystemPcieFunctionRead16(Function, &NewDevice->SavedCommand, SYSTEM_DEVICE_CONTEXT_COMMAND_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: reading the command register failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDeviceContextQuiesce(NewDevice);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: stopping the device failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDeviceContextMapRegisters(NewDevice);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: mapping the registers failed with status %x", Status);
        goto Cleanup;
    }

    if (0 != SharedRegionByteCount)
    {
        Status = SystemDeviceContextCreateShared(NewDevice, SharedRegionByteCount);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Create: creating the Shared region failed with status %x", Status);
            goto Cleanup;
        }
    }

    NewDevice->Next = SystemDeviceContexts;
    SystemDeviceContexts = NewDevice;
    *Device = NewDevice;

    LOG_INFO
    (
        u"Device %x:%x:%x.%x: vendor %x, device %x, Shared region of %u bytes",
        (UINT64)FunctionInformation.SegmentGroup,
        (UINT64)FunctionInformation.Bus,
        (UINT64)FunctionInformation.Device,
        (UINT64)FunctionInformation.Function,
        (UINT64)FunctionInformation.VendorId,
        (UINT64)FunctionInformation.DeviceId,
        NewDevice->Information.Shared.ByteCount
    );

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NewDevice)
        {
            UndoStatus = SystemDeviceContextRelease(NewDevice);
            if (E_OK != UndoStatus)
            {
                LOG_ERROR(u"Create: releasing the device failed with status %x", UndoStatus);
            }

            UndoStatus = SystemSlabFree(SystemDeviceContextRecordCache, (VOID **)&NewDevice);
            if (E_OK != UndoStatus)
            {
                LOG_ERROR(u"Create: freeing the record failed with status %x", UndoStatus);
            }
        }
    }

    return Status;
}

STATUS API SystemDeviceContextGetInformation(IN CONST SYSTEM_DEVICE_CONTEXT *Device, OUT SYSTEM_DEVICE_CONTEXT_INFORMATION *Information)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"GetInformation: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"GetInformation", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Information)
    {
        LOG_ERROR(u"GetInformation: information output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemoryCopy(Information, &Device->Information, sizeof(*Information));

Cleanup:
    return Status;
}

STATUS API SystemDeviceContextEnableDma(IN SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"EnableDma: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"EnableDma", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionSetCommand(Device->Function, SYSTEM_DEVICE_CONTEXT_COMMAND_BUS_MASTER, 0);
    if (E_OK != Status)
    {
        LOG_ERROR(u"EnableDma: turning bus mastering on for device %x failed with status %x", (UINT64)Device, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDeviceContextCutOff(IN SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"CutOff: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"CutOff", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionSetCommand(Device->Function, 0, SYSTEM_DEVICE_CONTEXT_COMMAND_BUS_MASTER);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CutOff: turning bus mastering off for device %x failed with status %x", (UINT64)Device, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDeviceContextDestroy(IN OUT SYSTEM_DEVICE_CONTEXT **Device)
{
    STATUS Status = E_OK;
    SYSTEM_DEVICE_CONTEXT **Link = NULL_PTR;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"Destroy: device pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Device)
    {
        LOG_ERROR(u"Destroy: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"Destroy", *Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Link = &SystemDeviceContexts;
    while ((NULL_PTR != *Link) && (*Link != *Device))
    {
        Link = &(*Link)->Next;
    }

    if (NULL_PTR == *Link)
    {
        LOG_ERROR(u"Destroy: device %x is not on the list", (UINT64)*Device);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemDeviceContextRelease(*Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: releasing device %x failed with status %x, it stays claimed", (UINT64)*Device, Status);
        goto Cleanup;
    }

    *Link = (*Link)->Next;

    Status = SystemSlabFree(SystemDeviceContextRecordCache, (VOID **)Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Destroy: freeing the record failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDeviceContextCheck(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"Check: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemDeviceContextRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"%s: device is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDeviceContextRecordCache, Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a live device", FunctionName, (UINT64)Device);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextQuiesce(IN SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;
    UINT16 BitsToSet = 0;
    UINT16 InterruptRegister = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"Quiesce: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"Quiesce", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead16(Device->Function, &InterruptRegister, SYSTEM_DEVICE_CONTEXT_INTERRUPT_OFFSET);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Quiesce: reading the interrupt pin failed with status %x", Status);
        goto Cleanup;
    }

    if (0 != ((InterruptRegister & SYSTEM_DEVICE_CONTEXT_INTERRUPT_PIN_MASK) >> SYSTEM_DEVICE_CONTEXT_INTERRUPT_PIN_SHIFT))
    {
        BitsToSet = SYSTEM_DEVICE_CONTEXT_COMMAND_INTERRUPT_DISABLE;
    }

    Status = SystemPcieFunctionSetCommand(Device->Function, BitsToSet, SYSTEM_DEVICE_CONTEXT_COMMAND_IO | SYSTEM_DEVICE_CONTEXT_COMMAND_MEMORY | SYSTEM_DEVICE_CONTEXT_COMMAND_BUS_MASTER);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Quiesce: stopping the device failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextMapRegisters(IN OUT SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;
    UINT32 Index = 0;
    PHYSICAL_ADDRESS PhysicalAddress = 0;
    UINT64 ByteCount = 0;
    UINT32 RegisterCount = 0;
    UINT32 MappedCount = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"MapRegisters: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"MapRegisters", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    while ((E_OK == Status) && (Index < DRIVER_BASE_ADDRESS_REGISTER_COUNT))
    {
        PhysicalAddress = 0;
        Status = SystemDeviceContextReadRegister(Device, &PhysicalAddress, &ByteCount, &RegisterCount, Index);
        if (E_OK != Status)
        {
            LOG_ERROR(u"MapRegisters: reading register %u failed with status %x", (UINT64)Index, Status);
        }
        else
        {
            if ((0 != ByteCount) && (0 == PhysicalAddress))
            {
                LOG_WARNING(u"MapRegisters: register %u of %u bytes has no address from the firmware", (UINT64)Index, ByteCount);
            }
            else if (0 != ByteCount)
            {
                Status = SystemDeviceMemoryMap
                (
                    &Device->Information.BaseAddressRegisters[Index],
                    PhysicalAddress,
                    ByteCount,
                    MemoryCacheUncacheable
                );
                if (E_OK == Status)
                {
                    LOG_INFO(u"Register %u: %u bytes at %x, mapped at %x", (UINT64)Index, ByteCount, PhysicalAddress, Device->Information.BaseAddressRegisters[Index]);
                    Device->Information.BaseAddressRegisterByteCounts[Index] = ByteCount;
                    MappedCount = MappedCount + 1;
                }
                else
                {
                    LOG_ERROR(u"MapRegisters: mapping register %u, %u bytes at %x, failed with status %x", (UINT64)Index, ByteCount, PhysicalAddress, Status);
                }
            }

        }
        Index = Index + RegisterCount;
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 != MappedCount)
    {
        Status = SystemPcieFunctionSetCommand(Device->Function, SYSTEM_DEVICE_CONTEXT_COMMAND_MEMORY, 0);
        if (E_OK != Status)
        {
            LOG_ERROR(u"MapRegisters: turning memory decoding on failed with status %x", Status);
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextReadRegister
(
    IN SYSTEM_DEVICE_CONTEXT *Device,
    OUT PHYSICAL_ADDRESS *PhysicalAddress,
    OUT UINT64 *ByteCount,
    OUT UINT32 *RegisterCount,
    IN UINT32 Index
)
{
    STATUS Status = E_OK;
    UINT32 Low = 0;
    UINT32 LowMask = 0;
    UINT32 High = 0;
    UINT32 HighMask = 0;
    UINT64 SizeMask = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"ReadRegister: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"ReadRegister", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((NULL_PTR == PhysicalAddress) || (NULL_PTR == ByteCount) || (NULL_PTR == RegisterCount))
    {
        LOG_ERROR(u"ReadRegister: an output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PhysicalAddress)
    {
        LOG_ERROR(u"ReadRegister: physical address output is not 0 on entry: %x", *PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *ByteCount = 0;
    if (Index >= DRIVER_BASE_ADDRESS_REGISTER_COUNT)
    {
        LOG_ERROR(u"ReadRegister: register %u does not exist", (UINT64)Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextSizeRegister(Device, &Low, &LowMask, Index);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadRegister: sizing register %u failed with status %x", (UINT64)Index, Status);
        goto Cleanup;
    }

    *RegisterCount = 1;
    if (0 != (Low & SYSTEM_DEVICE_CONTEXT_REGISTER_IO))
    {
        goto Cleanup;
    }

    if (SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_64_BIT == ((Low & SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_MASK) >> SYSTEM_DEVICE_CONTEXT_REGISTER_TYPE_SHIFT))
    {
        if ((DRIVER_BASE_ADDRESS_REGISTER_COUNT - 1) == Index)
        {
            LOG_ERROR(u"ReadRegister: the last register says it is 64 bits wide");
            Status = E_IO_ERROR;
            goto Cleanup;
        }

        Status = SystemDeviceContextSizeRegister(Device, &High, &HighMask, Index + 1);
        if (E_OK != Status)
        {
            LOG_ERROR(u"ReadRegister: sizing the upper half of register %u failed with status %x", (UINT64)Index, Status);
            goto Cleanup;
        }

        *RegisterCount = 2;
    }

    SizeMask = (((UINT64)HighMask << 32) | LowMask) & SYSTEM_DEVICE_CONTEXT_REGISTER_ADDRESS_MASK;
    if (0 == SizeMask)
    {
        goto Cleanup;
    }

    if (1 == *RegisterCount)
    {
        SizeMask |= SYSTEM_DEVICE_CONTEXT_REGISTER_HIGH_MASK;
    }

    if (0 != (~SizeMask & (~SizeMask + 1)))
    {
        LOG_ERROR(u"ReadRegister: register %u answers %x, which is no size", (UINT64)Index, SizeMask);
        Status = E_IO_ERROR;
        goto Cleanup;
    }

    *ByteCount = ~SizeMask + 1;
    *PhysicalAddress = (((UINT64)High << 32) | Low) & SYSTEM_DEVICE_CONTEXT_REGISTER_ADDRESS_MASK;

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextSizeRegister(IN SYSTEM_DEVICE_CONTEXT *Device, OUT UINT32 *Original, OUT UINT32 *SizeMask, IN UINT32 Index)
{
    STATUS Status = E_OK;
    UINT32 Offset = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"SizeRegister: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"SizeRegister", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((NULL_PTR == Original) || (NULL_PTR == SizeMask))
    {
        LOG_ERROR(u"SizeRegister: an output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Index >= DRIVER_BASE_ADDRESS_REGISTER_COUNT)
    {
        LOG_ERROR(u"SizeRegister: register %u does not exist", (UINT64)Index);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Offset = SYSTEM_DEVICE_CONTEXT_BASE_ADDRESS_REGISTER_OFFSET + (Index * SYSTEM_DEVICE_CONTEXT_BASE_ADDRESS_REGISTER_BYTE_COUNT);
    Status = SystemPcieFunctionRead32(Device->Function, Original, Offset);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SizeRegister: reading register %u failed with status %x", (UINT64)Index, Status);
        goto Cleanup;
    }

    Status = SystemPcieFunctionWrite32(Device->Function, SYSTEM_DEVICE_CONTEXT_REGISTER_ALL_ONES_MASK, Offset);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SizeRegister: writing ones to register %u failed with status %x", (UINT64)Index, Status);
        goto Cleanup;
    }

    Status = SystemPcieFunctionRead32(Device->Function, SizeMask, Offset);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SizeRegister: reading the size of register %u failed with status %x", (UINT64)Index, Status);
        goto Cleanup;
    }

    Status = SystemPcieFunctionWrite32(Device->Function, *Original, Offset);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SizeRegister: putting register %u back failed with status %x", (UINT64)Index, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextCreateShared(IN OUT SYSTEM_DEVICE_CONTEXT *Device, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;
    UINT64 ReservedByteCount = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"CreateShared: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"CreateShared", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"CreateShared: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDmaRegionCreate(&Device->SharedRegion, ByteCount, SYSTEM_DMA_REGION_FLAG_BELOW_4GIB);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateShared: creating %u bytes failed with status %x", ByteCount, Status);
        goto Cleanup;
    }

    Status = SystemDmaRegionGetInformation
    (
        Device->SharedRegion,
        &Device->Information.Shared.VirtualAddress,
        &Device->Information.Shared.DeviceAddress,
        &Device->Information.Shared.ByteCount,
        &ReservedByteCount
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateShared: reading the region failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDeviceContextRelease(IN OUT SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;
    UINT64 Index = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"Release: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDeviceContextCheck(u"Release", Device);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDeviceContextCutOff(Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Release: device %x is not cut off, its memory is kept", (UINT64)Device);
        goto Cleanup;
    }

    if (NULL_PTR != Device->SharedRegion)
    {
        Status = SystemDmaRegionDestroy(&Device->SharedRegion);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Release: destroying the Shared region failed with status %x", Status);
            goto Cleanup;
        }
        MemorySet(&Device->Information.Shared, 0, sizeof(Device->Information.Shared));
    }

    while ((E_OK == Status) && (Index < DRIVER_BASE_ADDRESS_REGISTER_COUNT))
    {
        if (0 != Device->Information.BaseAddressRegisters[Index])
        {
            Status = SystemDeviceMemoryUnmap(&Device->Information.BaseAddressRegisters[Index]);
            if (E_OK == Status)
            {
                Device->Information.BaseAddressRegisterByteCounts[Index] = 0;
            }
            else
            {
                LOG_ERROR(u"Release: unmapping register %u failed with status %x", (UINT64)Index, Status);
            }
        }

        Index = Index + 1;
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPcieFunctionSetCommand
    (
        Device->Function,
        Device->SavedCommand & SYSTEM_DEVICE_CONTEXT_COMMAND_RESTORED,
        ~Device->SavedCommand & SYSTEM_DEVICE_CONTEXT_COMMAND_RESTORED
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Release: putting the command register back failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}
