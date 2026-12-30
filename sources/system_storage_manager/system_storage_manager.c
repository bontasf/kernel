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

#include "system_storage_manager.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_slab.h"
#include "system_pcie.h"
#include "system_device_context.h"
#include "system_driver_registry.h"
#include "system_driver_slot.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_STORAGE_MANAGER"

#define SYSTEM_STORAGE_MANAGER_CLASS_CODE   (0x01)

#define SYSTEM_STORAGE_MANAGER_MODEL_LENGTH (sizeof(((BLOCK_UNIT_INFORMATION *)NULL_PTR)->Model))

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_STORAGE_CONTROLLER SYSTEM_STORAGE_CONTROLLER;

/* The slot owns the device, system_block knows the disks */
typedef struct _SYSTEM_STORAGE_CONTROLLER
{
    SYSTEM_STORAGE_CONTROLLER *Next;
    UINT16 SlotIndex;
} SYSTEM_STORAGE_CONTROLLER;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemStorageControllerRecordCache = NULL_PTR;

/* In the order they were found */
static SYSTEM_STORAGE_CONTROLLER *SystemStorageControllers = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemStorageManagerStartController(IN SYSTEM_PCIE_FUNCTION *Function, IN CONST SYSTEM_PCIE_FUNCTION_INFORMATION *Information);

static STATUS API SystemStorageManagerLogUnits(VOID);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemStorageManagerInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemStorageControllerRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemStorageControllerRecordCache, KernelArena, u"STORAGE_CONTROLLER", sizeof(SYSTEM_STORAGE_CONTROLLER));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the controller record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemStorageManagerStart(VOID)
{
    STATUS Status = E_OK;
    STATUS StartStatus = E_OK;
    STATUS FirstFailure = E_OK;
    SYSTEM_PCIE_FUNCTION *Function = NULL_PTR;
    SYSTEM_PCIE_FUNCTION *Previous = NULL_PTR;
    SYSTEM_PCIE_FUNCTION_INFORMATION Information;

    if (NULL_PTR == SystemStorageControllerRecordCache)
    {
        LOG_ERROR(u"Start: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != SystemStorageControllers)
    {
        LOG_ERROR(u"Start: already started");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemPcieFunctionGetNext(&Function, NULL_PTR);
    while (E_OK == Status)
    {
        MemorySet(&Information, 0, sizeof(Information));
        Status = SystemPcieFunctionGetInformation(Function, &Information);
        if ((E_OK == Status) && (SYSTEM_STORAGE_MANAGER_CLASS_CODE == Information.ClassCode))
        {
            StartStatus = SystemStorageManagerStartController(Function, &Information);
            if (E_OK != StartStatus)
            {
                LOG_ERROR(u"Start: going on without the controller at %u:%u.%u, status %x", (UINT64)Information.Bus, (UINT64)Information.Device, (UINT64)Information.Function, StartStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = StartStatus;
                }
            }
        }

        if (E_OK == Status)
        {
            Previous = Function;
            Function = NULL_PTR;
            Status = SystemPcieFunctionGetNext(&Function, Previous);
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"Start: walking the PCIe functions failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemStorageManagerLogUnits();
    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: listing the disks failed with status %x", Status);
        goto Cleanup;
    }

    Status = FirstFailure;

Cleanup:
    return Status;
}

STATUS API SystemStorageManagerGetUnit(OUT RESOURCE_ID *Device, OUT BLOCK_UNIT_INFORMATION *Information, IN UINT64 Index)
{
    STATUS Status = E_OK;
    SYSTEM_STORAGE_CONTROLLER *Controller = NULL_PTR;
    RESOURCE_ID FoundDevice;
    UINT64 RemainingCount = Index;
    UINT32 UnitIndex = 0;
    BOOLEAN IsFound = FALSE;

    if (NULL_PTR == SystemStorageControllerRecordCache)
    {
        LOG_ERROR(u"GetUnit: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Device) || (NULL_PTR == Information))
    {
        LOG_ERROR(u"GetUnit: device or information output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&FoundDevice, 0, sizeof(FoundDevice));
    Controller = SystemStorageControllers;
    while ((E_OK == Status) && (NULL_PTR != Controller) && (FALSE == IsFound))
    {
        Status = SystemBlockFindUnit(&FoundDevice, Controller->SlotIndex, UnitIndex);
        if (E_OK == Status)
        {
            if (0 == RemainingCount)
            {
                IsFound = TRUE;
            }
            else
            {
                RemainingCount = RemainingCount - 1;
                UnitIndex = UnitIndex + 1;
            }
        }
        else if (E_NOT_FOUND == Status)
        {
            Controller = Controller->Next;
            UnitIndex = 0;
            Status = E_OK;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"GetUnit: looking for disk %u failed with status %x", Index, Status);
        goto Cleanup;
    }

    if (FALSE == IsFound)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    Status = SystemBlockGetUnit(Information, &FoundDevice);
    if (E_OK != Status)
    {
        LOG_ERROR(u"GetUnit: no information for disk %u, status %x", Index, Status);
        goto Cleanup;
    }

    MemoryCopy(Device, &FoundDevice, sizeof(*Device));

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemStorageManagerStartController(IN SYSTEM_PCIE_FUNCTION *Function, IN CONST SYSTEM_PCIE_FUNCTION_INFORMATION *Information)
{
    STATUS Status = E_OK;
    STATUS CleanupStatus = E_OK;
    SYSTEM_STORAGE_CONTROLLER *Controller = NULL_PTR;
    SYSTEM_DEVICE_CONTEXT *Device = NULL_PTR;
    SYSTEM_STORAGE_CONTROLLER **Link = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;
    UINT16 SlotIndex = 0;

    if ((NULL_PTR == Function) || (NULL_PTR == Information))
    {
        LOG_ERROR(u"StartController: function or information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SYSTEM_STORAGE_MANAGER_CLASS_CODE != Information->ClassCode)
    {
        LOG_ERROR(u"StartController: class %x is not a disk controller", (UINT64)Information->ClassCode);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryFind(&Driver, InterfaceTypeBlockDevice, Information->ClassCode, Information->SubclassCode, Information->ProgrammingInterface);
    if (E_NOT_FOUND == Status)
    {
        LOG_INFO(u"No driver for the controller at %u:%u.%u, class %x %x %x", (UINT64)Information->Bus, (UINT64)Information->Device, (UINT64)Information->Function, (UINT64)Information->ClassCode, (UINT64)Information->SubclassCode, (UINT64)Information->ProgrammingInterface);
        Status = E_OK;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"StartController: finding a driver failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemStorageControllerRecordCache, (VOID **)&Controller);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartController: allocating the controller record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDeviceContextCreate(&Device, Function, ((CONST BLOCK_DEVICE *)Driver)->SharedRegionByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartController: creating the device for %s failed with status %x", Driver->Name, Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotCreate(&SlotIndex, Driver->InterfaceType, Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartController: creating a slot for %s failed with status %x", Driver->Name, Status);
        goto Cleanup;
    }
    Device = NULL_PTR;

    MemorySet(Controller, 0, sizeof(*Controller));
    Controller->SlotIndex = SlotIndex;

    Link = &SystemStorageControllers;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }

    *Link = Controller;
    Controller = NULL_PTR;

    Status = SystemDriverSlotCommit(SlotIndex, Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartController: starting %s in slot %u failed with status %x", Driver->Name, (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != Device)
        {
            CleanupStatus = SystemDeviceContextDestroy(&Device);
            if (E_OK != CleanupStatus)
            {
                LOG_ERROR(u"StartController: destroying the device failed with status %x", CleanupStatus);
            }
        }

        if (NULL_PTR != Controller)
        {
            CleanupStatus = SystemSlabFree(SystemStorageControllerRecordCache, (VOID **)&Controller);
            if (E_OK != CleanupStatus)
            {
                LOG_ERROR(u"StartController: freeing the controller record failed with status %x", CleanupStatus);
            }
        }
    }

    return Status;
}

static STATUS API SystemStorageManagerLogUnits(VOID)
{
    STATUS Status = E_OK;
    RESOURCE_ID Device;
    BLOCK_UNIT_INFORMATION Information;
    CHAR16 Model[SYSTEM_STORAGE_MANAGER_MODEL_LENGTH + 1];
    UINT64 Length = 0;
    UINT64 Index = 0;

    while (E_OK == Status)
    {
        MemorySet(&Device, 0, sizeof(Device));
        MemorySet(&Information, 0, sizeof(Information));
        Status = SystemStorageManagerGetUnit(&Device, &Information, Index);
        if (E_OK == Status)
        {
            Char8ToChar16(Information.Model, Model, SYSTEM_STORAGE_MANAGER_MODEL_LENGTH);

            Length = SYSTEM_STORAGE_MANAGER_MODEL_LENGTH;
            while ((0 != Length) && (u' ' == Model[Length - 1]))
            {
                Length = Length - 1;
                Model[Length] = 0;
            }

            LOG_INFO(u"Disk %u: %s, %u sectors of %u bytes", Index, Model, Information.SectorCount, (UINT64)Information.SectorByteCount);
            Index = Index + 1;
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"LogUnits: reading disk %u failed with status %x", Index, Status);
        goto Cleanup;
    }

    LOG_INFO(u"Disks in the machine: %u", Index);
    Status = E_OK;

Cleanup:
    return Status;
}
