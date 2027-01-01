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

#include "system_driver_slot.h"

#include "status.h"
#include "driver_services.h"
#include "utils.h"
#include "system_slab.h"
#include "system_log.h"
#include "system_driver_services.h"
#include "system_block.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DRIVER_SLOT"

#define SYSTEM_DRIVER_SLOT_LAST_INDEX   (0xFFFF)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DRIVER_SLOT SYSTEM_DRIVER_SLOT;

typedef struct _SYSTEM_DRIVER_SLOT
{
    SYSTEM_DRIVER_SLOT *Next;
    UINT16 SlotIndex;
    BOOLEAN IsQuarantined;
    DRIVER_INTERFACE_TYPE InterfaceType;
    SYSTEM_DEVICE_CONTEXT *Device;
    CONST SYSTEM_VOLUME *Volume;
    SYSTEM_DRIVER_INSTANCE *Instance;
    UINT64 CallerCount;
} SYSTEM_DRIVER_SLOT;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemDriverSlotRecordCache = NULL_PTR;

static SYSTEM_DRIVER_SLOT *SystemDriverSlots = NULL_PTR;

/* Slot 0 does not exist */
static UINT16 SystemDriverSlotLastIndex = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemDriverSlotFind(IN CONST CHAR16 *FunctionName, IN UINT16 SlotIndex, OUT SYSTEM_DRIVER_SLOT **Slot);

static STATUS API SystemDriverSlotStart
(
    IN CONST DRIVER_HEADER *Driver,
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    IN UINT16 SlotIndex,
    IN OPTIONAL SYSTEM_DEVICE_CONTEXT *Device,
    IN OPTIONAL CONST SYSTEM_VOLUME *Volume
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverSlotInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemDriverSlotRecordCache)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&KernelArena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: reading the kernel's arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemDriverSlotRecordCache, KernelArena, u"SLOT", sizeof(SYSTEM_DRIVER_SLOT));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the slot record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotCreate(OUT UINT16 *SlotIndex, IN DRIVER_INTERFACE_TYPE InterfaceType, IN OPTIONAL SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;
    SYSTEM_DRIVER_SLOT *CurrentSlot = NULL_PTR;
    SYSTEM_DEVICE_CONTEXT_INFORMATION Information;

    if (NULL_PTR == SystemDriverSlotRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == SlotIndex)
    {
        LOG_ERROR(u"Create: slot index output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (InterfaceTypeNone == InterfaceType)
    {
        LOG_ERROR(u"Create: a slot needs an interface type");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Device)
    {
        MemorySet(&Information, 0, sizeof(Information));
        Status = SystemDeviceContextGetInformation(Device, &Information);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Create: reading device %x failed with status %x", (UINT64)Device, Status);
            goto Cleanup;
        }

        CurrentSlot = SystemDriverSlots;
        while ((NULL_PTR != CurrentSlot) && (E_OK == Status))
        {
            if (CurrentSlot->Device == Device)
            {
                LOG_ERROR(u"Create: device %x already belongs to slot %u", (UINT64)Device, (UINT64)CurrentSlot->SlotIndex);
                Status = E_BUSY;
            }

            CurrentSlot = CurrentSlot->Next;
        }
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SYSTEM_DRIVER_SLOT_LAST_INDEX == SystemDriverSlotLastIndex)
    {
        LOG_ERROR(u"Create: all %u slot numbers are used", (UINT64)SYSTEM_DRIVER_SLOT_LAST_INDEX);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemDriverSlotRecordCache, (VOID **)&Slot);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the slot record failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(Slot, 0, sizeof(SYSTEM_DRIVER_SLOT));
    SystemDriverSlotLastIndex = SystemDriverSlotLastIndex + 1;
    Slot->SlotIndex = SystemDriverSlotLastIndex;
    Slot->InterfaceType = InterfaceType;
    Slot->Device = Device;

    Slot->Next = SystemDriverSlots;
    SystemDriverSlots = Slot;

    *SlotIndex = Slot->SlotIndex;

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotSetVolume(IN UINT16 SlotIndex, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;
    SYSTEM_DRIVER_SLOT *CurrentSlot = NULL_PTR;

    if (NULL_PTR == Volume)
    {
        LOG_ERROR(u"SetVolume: volume is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"SetVolume: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotFind(u"SetVolume", SlotIndex, &Slot);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (InterfaceTypeFileSystem != Slot->InterfaceType)
    {
        LOG_ERROR(u"SetVolume: slot %u is for interface type %u, only a file system has a volume", (UINT64)SlotIndex, (UINT64)Slot->InterfaceType);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Slot->Volume)
    {
        LOG_ERROR(u"SetVolume: slot %u already has volume %x", (UINT64)SlotIndex, (UINT64)Slot->Volume);
        Status = E_BUSY;
        goto Cleanup;
    }

    CurrentSlot = SystemDriverSlots;
    while ((NULL_PTR != CurrentSlot) && (E_OK == Status))
    {
        if (Volume == CurrentSlot->Volume)
        {
            LOG_ERROR(u"SetVolume: volume %x already belongs to slot %u", (UINT64)Volume, (UINT64)CurrentSlot->SlotIndex);
            Status = E_BUSY;
        }
        CurrentSlot = CurrentSlot->Next;
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Slot->Volume = Volume;

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotCommit(IN UINT16 SlotIndex, IN CONST DRIVER_HEADER *Driver)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;
    SYSTEM_DRIVER_INSTANCE *NewInstance = NULL_PTR;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"Commit: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"Commit: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotFind(u"Commit", SlotIndex, &Slot);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR != Slot->Instance)
    {
        LOG_ERROR(u"Commit: slot %u already has a driver", (UINT64)SlotIndex);
        Status = E_BUSY;
        goto Cleanup;
    }

    if (Driver->InterfaceType != Slot->InterfaceType)
    {
        LOG_ERROR(u"Commit: slot %u is for interface type %u, the driver has %u", (UINT64)SlotIndex, (UINT64)Slot->InterfaceType, (UINT64)Driver->InterfaceType);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((HandoffNone != Driver->Handoff) != (NULL_PTR != Slot->Device))
    {
        LOG_ERROR(u"Commit: %s has handoff class %u, slot %u has device %x", Driver->Name, (UINT64)Driver->Handoff, (UINT64)SlotIndex, (UINT64)Slot->Device);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((InterfaceTypeFileSystem == Driver->InterfaceType) != (NULL_PTR != Slot->Volume))
    {
        LOG_ERROR(u"Commit: %s has interface type %u, slot %u has volume %x", Driver->Name, (UINT64)Driver->InterfaceType, (UINT64)SlotIndex, (UINT64)Slot->Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotStart(Driver, &NewInstance, SlotIndex, Slot->Device, Slot->Volume);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Commit: starting %s for slot %u failed with status %x", Driver->Name, (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Slot->Instance = NewInstance;
    Slot->IsQuarantined = FALSE;

    LOG_INFO(u"Slot %u: %s serving", (UINT64)SlotIndex, Driver->Name);

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotAcquire(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex, IN DRIVER_INTERFACE_TYPE InterfaceType)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Acquire: instance output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Instance)
    {
        LOG_ERROR(u"Acquire: instance output is not NULL on entry: %x", (UINT64)*Instance);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"Acquire: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotFind(u"Acquire", SlotIndex, &Slot);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (InterfaceType != Slot->InterfaceType)
    {
        LOG_ERROR(u"Acquire: slot %u is for interface type %u, not %u", (UINT64)SlotIndex, (UINT64)Slot->InterfaceType, (UINT64)InterfaceType);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (TRUE == Slot->IsQuarantined)
    {
        LOG_ERROR(u"Acquire: slot %u is quarantined", (UINT64)SlotIndex);
        Status = E_SLOT_QUARANTINED;
        goto Cleanup;
    }

    if (NULL_PTR == Slot->Instance)
    {
        LOG_ERROR(u"Acquire: slot %u is empty", (UINT64)SlotIndex);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    Slot->CallerCount = Slot->CallerCount + 1;
    *Instance = Slot->Instance;

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotRelease(IN UINT16 SlotIndex, IN OUT SYSTEM_DRIVER_INSTANCE **Instance)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;

    if ((NULL_PTR == Instance) || (NULL_PTR == *Instance))
    {
        LOG_ERROR(u"Release: instance pointer or instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"Release: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotFind(u"Release", SlotIndex, &Slot);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (*Instance != Slot->Instance)
    {
        LOG_ERROR(u"Release: instance %x does not serve slot %u", (UINT64)*Instance, (UINT64)SlotIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Slot->CallerCount)
    {
        LOG_ERROR(u"Release: nobody holds slot %u", (UINT64)SlotIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Slot->CallerCount = Slot->CallerCount - 1;
    *Instance = NULL_PTR;

Cleanup:
    return Status;
}

STATUS API SystemDriverSlotEnd(IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *Slot = NULL_PTR;

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"End: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotFind(u"End", SlotIndex, &Slot);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Slot->Instance)
    {
        LOG_ERROR(u"End: slot %u has no instance", (UINT64)SlotIndex);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (0 != Slot->CallerCount)
    {
        LOG_ERROR(u"End: slot %u is still held by %u callers", (UINT64)SlotIndex, Slot->CallerCount);
        Status = E_BUSY;
        goto Cleanup;
    }

    Slot->IsQuarantined = TRUE;

    Status = SystemDriverInstanceEnd(&Slot->Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"End: ending the instance of slot %u failed with status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    if (InterfaceTypeBlockDevice == Slot->InterfaceType)
    {
        Status = SystemBlockForgetUnits(SlotIndex);
        if (E_OK != Status)
        {
            LOG_ERROR(u"End: forgetting the units of slot %u failed with status %x", (UINT64)SlotIndex, Status);
            goto Cleanup;
        }
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDriverSlotFind(IN CONST CHAR16 *FunctionName, IN UINT16 SlotIndex, OUT SYSTEM_DRIVER_SLOT **Slot)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_SLOT *CurrentSlot = NULL_PTR;
    SYSTEM_DRIVER_SLOT *FoundSlot = NULL_PTR;

    if ((NULL_PTR == FunctionName) || (NULL_PTR == Slot))
    {
        LOG_ERROR(u"Find: function name or slot output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Slot)
    {
        LOG_ERROR(u"%s: slot output is not NULL on entry: %x", FunctionName, (UINT64)*Slot);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemDriverSlotRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    CurrentSlot = SystemDriverSlots;
    while ((NULL_PTR != CurrentSlot) && (NULL_PTR == FoundSlot))
    {
        if (SlotIndex == CurrentSlot->SlotIndex)
        {
            FoundSlot = CurrentSlot;
        }
        CurrentSlot = CurrentSlot->Next;
    }

    if (NULL_PTR == FoundSlot)
    {
        LOG_ERROR(u"%s: slot %u does not exist", FunctionName, (UINT64)SlotIndex);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Slot = FoundSlot;

Cleanup:
    return Status;
}

static STATUS API SystemDriverSlotStart
(
    IN CONST DRIVER_HEADER *Driver,
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    IN UINT16 SlotIndex,
    IN OPTIONAL SYSTEM_DEVICE_CONTEXT *Device,
    IN OPTIONAL CONST SYSTEM_VOLUME *Volume
)
{
    STATUS Status = E_OK;
    STATUS UndoStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *NewInstance = NULL_PTR;
    DRIVER_CONFIGURATION DriverConfiguration;
    DRIVER_CONTEXT DriverContext;
    CONST DRIVER_SERVICES_COMMON *CommonServices = NULL_PTR;
    CONST DEVICE_SERVICES *DeviceServices = NULL_PTR;
    CONST FILE_SYSTEM_SERVICES *FileSystemServices = NULL_PTR;
    UINT32 UnitCount = 0;
    SYSTEM_DEVICE_CONTEXT_INFORMATION Information;
    SYSTEM_VOLUME_INFORMATION VolumeInformation;

    if ((NULL_PTR == Driver) || (NULL_PTR == Instance))
    {
        LOG_ERROR(u"Start: driver or instance output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Instance)
    {
        LOG_ERROR(u"Start: instance output is not NULL on entry: %x", (UINT64)*Instance);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCreate(&NewInstance, Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: creating the instance failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(&DriverContext, 0, sizeof(DriverContext));
    Status = SystemDriverInstanceGetInformation(NewInstance, &DriverContext, NULL_PTR, NULL_PTR, NULL_PTR);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: reading the context of the instance failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDriverServicesGetCommon(&CommonServices);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: reading the common services failed with status %x", Status);
        goto Cleanup;
    }

    if (InterfaceTypeBlockDevice == Driver->InterfaceType)
    {
        Status = SystemDriverServicesGetDevice(&DeviceServices);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: reading the device services failed with status %x", Status);
            goto Cleanup;
        }
    }

    if (InterfaceTypeFileSystem == Driver->InterfaceType)
    {
        Status = SystemDriverServicesGetFileSystem(&FileSystemServices);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: reading the file system services failed with status %x", Status);
            goto Cleanup;
        }
    }

    MemorySet(&DriverConfiguration, 0, sizeof(DriverConfiguration));
    DriverConfiguration.StructSize = sizeof(DriverConfiguration);
    MemoryCopy(&DriverConfiguration.Context, &DriverContext, sizeof(DriverConfiguration.Context));
    DriverConfiguration.CommonServices = CommonServices;
    DriverConfiguration.DeviceServices = DeviceServices;
    DriverConfiguration.FileSystemServices = FileSystemServices;

    if (NULL_PTR != Device)
    {
        MemorySet(&Information, 0, sizeof(Information));
        Status = SystemDeviceContextGetInformation(Device, &Information);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: reading device %x failed with status %x", (UINT64)Device, Status);
            goto Cleanup;
        }

        MemoryCopy
        (
            &DriverConfiguration.BaseAddressRegisters,
            &Information.BaseAddressRegisters,
            sizeof(DriverConfiguration.BaseAddressRegisters)
        );
        MemoryCopy
        (
            &DriverConfiguration.BaseAddressRegisterByteCounts,
            &Information.BaseAddressRegisterByteCounts,
            sizeof(DriverConfiguration.BaseAddressRegisterByteCounts)
        );
        MemoryCopy
        (
            &DriverConfiguration.Shared,
            &Information.Shared,
            sizeof(DriverConfiguration.Shared)
        );
    }

    if (NULL_PTR != Volume)
    {
        MemorySet(&VolumeInformation, 0, sizeof(VolumeInformation));
        Status = SystemVolumeGetInformation(&VolumeInformation, Volume);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: reading volume %x failed with status %x", (UINT64)Volume, Status);
            goto Cleanup;
        }

        DriverConfiguration.SectorByteCount = VolumeInformation.SectorByteCount;
        DriverConfiguration.SectorCount = VolumeInformation.SectorCount;

        Status = SystemDriverInstanceSetVolume(NewInstance, Volume);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: giving volume %x to the instance failed with status %x", (UINT64)Volume, Status);
            goto Cleanup;
        }
    }

    Status = SystemDriverInstancePrepare(NewInstance, &DriverConfiguration);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: preparing the driver failed with status %x", Status);
        goto Cleanup;
    }

    if (NULL_PTR != Device)
    {
        Status = SystemDriverInstanceAttachDevice(NewInstance, Device);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: attaching device %x failed with status %x", (UINT64)Device, Status);
            goto Cleanup;
        }
    }

    if (InterfaceTypeBlockDevice == Driver->InterfaceType)
    {
        Status = SystemBlockIdentifyUnits(NewInstance, &UnitCount, SlotIndex);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Start: finding the units of slot %u failed with status %x", (UINT64)SlotIndex, Status);
            goto Cleanup;
        }

        LOG_INFO(u"Slot %u: %u units", (UINT64)SlotIndex, (UINT64)UnitCount);
    }

    *Instance = NewInstance;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NewInstance)
        {
            UndoStatus = SystemDriverInstanceEnd(&NewInstance);
            if (E_OK != UndoStatus)
            {
                LOG_ERROR(u"Start: ending instance %x failed with status %x", (UINT64)NewInstance, UndoStatus);
            }
        }
    }

    return Status;
}
