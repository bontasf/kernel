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

#include "system_driver_registry.h"

#include "system_log.h"
#include "storage/block_device.h"
#include "storage/partition_scheme.h"
#include "storage/file_system.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DRIVER_REGISTRY"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DRIVER_REGISTRY_ENTRY
{
    CONST DRIVER_HEADER *Driver;
    UINT8 ClassCode;
    UINT8 SubclassCode;
    UINT8 ProgrammingInterface;
} SYSTEM_DRIVER_REGISTRY_ENTRY;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

/* Set by the linker script */
extern CONST UINT8 KernelImageTextStart[];
extern CONST UINT8 KernelImageTextEnd[];

extern CONST BLOCK_DEVICE AhciDriver;
extern CONST PARTITION_SCHEME GuidPartitionTableDriver;
extern CONST FILE_SYSTEM Fat32Driver;

/* The last entry has no driver */
static CONST SYSTEM_DRIVER_REGISTRY_ENTRY SystemDriverRegistryEntries[] =
{
    /* Mass storage, Serial ATA, AHCI */
    { &AhciDriver.Header, 0x01, 0x06, 0x01 },
    /* Partition schemes have no device, so no class */
    { &GuidPartitionTableDriver.Header, 0, 0, 0 },
    /* File systems lie on a volume, so no class either */
    { &Fat32Driver.Header, 0, 0, 0 },
    { NULL_PTR, 0, 0, 0 },
};

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemDriverRegistryCheckBlockDevice(IN CONST BLOCK_DEVICE *Driver);

static STATUS API SystemDriverRegistryCheckPartitionScheme(IN CONST PARTITION_SCHEME *Driver);

static STATUS API SystemDriverRegistryCheckFileSystem(IN CONST FILE_SYSTEM *Driver);

static STATUS API SystemDriverRegistryCheckEntryPoint(IN CONST CHAR16 *Name, IN VIRTUAL_ADDRESS EntryPoint, IN BOOLEAN IsRequired);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverRegistryCheck(IN CONST DRIVER_HEADER *Driver)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"Check: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Driver->StructSize < sizeof(*Driver))
    {
        LOG_ERROR(u"Check: %u bytes is less than a header of %u", (UINT64)Driver->StructSize, (UINT64)sizeof(*Driver));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (DRIVER_BINARY_INTERFACE_VERSION != Driver->BinaryInterfaceVersion)
    {
        LOG_ERROR(u"Check: interface version %u, expected %u", (UINT64)Driver->BinaryInterfaceVersion, (UINT64)DRIVER_BINARY_INTERFACE_VERSION);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Driver->Name)
    {
        LOG_ERROR(u"Check: driver %x has no name", (UINT64)Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Driver->Handoff >= HandoffClassCount)
    {
        LOG_ERROR(u"Check: unknown handoff class %u", (UINT64)Driver->Handoff);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Prepare", (VIRTUAL_ADDRESS)Driver->Prepare, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Teardown", (VIRTUAL_ADDRESS)Driver->Teardown, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"AttachDevice", (VIRTUAL_ADDRESS)Driver->AttachDevice, (HandoffNone != Driver->Handoff));
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"DetachDevice", (VIRTUAL_ADDRESS)Driver->DetachDevice, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"AdoptDevice", (VIRTUAL_ADDRESS)Driver->AdoptDevice, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"AdoptObject", (VIRTUAL_ADDRESS)Driver->AdoptObject, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"ReleaseObject", (VIRTUAL_ADDRESS)Driver->ReleaseObject, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"FlushGlobal", (VIRTUAL_ADDRESS)Driver->FlushGlobal, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"HandleInterrupt", (VIRTUAL_ADDRESS)Driver->HandleInterrupt, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Recover", (VIRTUAL_ADDRESS)Driver->Recover, FALSE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (InterfaceTypeBlockDevice == Driver->InterfaceType)
    {
        Status = SystemDriverRegistryCheckBlockDevice((CONST BLOCK_DEVICE *)Driver);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else if (InterfaceTypePartitionScheme == Driver->InterfaceType)
    {
        Status = SystemDriverRegistryCheckPartitionScheme((CONST PARTITION_SCHEME *)Driver);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else if (InterfaceTypeFileSystem == Driver->InterfaceType)
    {
        Status = SystemDriverRegistryCheckFileSystem((CONST FILE_SYSTEM *)Driver);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
    }
    else
    {
        LOG_ERROR(u"Check: interface type %u is not supported", (UINT64)Driver->InterfaceType);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverRegistryFind
(
    OUT CONST DRIVER_HEADER **Driver,
    IN DRIVER_INTERFACE_TYPE InterfaceType,
    IN UINT8 ClassCode,
    IN UINT8 SubclassCode,
    IN UINT8 ProgrammingInterface
)
{
    STATUS Status = E_OK;
    UINT64 DriverIndex = 0;
    CONST DRIVER_HEADER *FoundDriver = NULL_PTR;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"Find: driver output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Driver)
    {
        LOG_ERROR(u"Find: driver output is not NULL on entry: %x", (UINT64)*Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while ((NULL_PTR != SystemDriverRegistryEntries[DriverIndex].Driver) && (NULL_PTR == FoundDriver))
    {
        if ((InterfaceType == SystemDriverRegistryEntries[DriverIndex].Driver->InterfaceType) &&
            (ClassCode == SystemDriverRegistryEntries[DriverIndex].ClassCode) &&
            (SubclassCode == SystemDriverRegistryEntries[DriverIndex].SubclassCode) &&
            (ProgrammingInterface == SystemDriverRegistryEntries[DriverIndex].ProgrammingInterface))
        {
            FoundDriver = SystemDriverRegistryEntries[DriverIndex].Driver;
        }

        DriverIndex ++;
    }

    if (NULL_PTR == FoundDriver)
    {
        LOG_DEBUG(u"Find: no driver for class %x %x %x", (UINT64)ClassCode, (UINT64)SubclassCode, (UINT64)ProgrammingInterface);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Driver = FoundDriver;

Cleanup:
    return Status;
}

STATUS API SystemDriverRegistryGetByIndex(OUT CONST DRIVER_HEADER **Driver, IN DRIVER_INTERFACE_TYPE InterfaceType, IN UINT64 Index)
{
    STATUS Status = E_OK;
    CONST DRIVER_HEADER *FoundDriver = NULL_PTR;
    UINT64 DriverIndex = 0;
    UINT64 MatchIndex = 0;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"GetByIndex: driver output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Driver)
    {
        LOG_ERROR(u"GetByIndex: driver output is not NULL on entry: %x", (UINT64)*Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while ((NULL_PTR != SystemDriverRegistryEntries[DriverIndex].Driver) && (NULL_PTR == FoundDriver))
    {
        if (InterfaceType == SystemDriverRegistryEntries[DriverIndex].Driver->InterfaceType)
        {
            if (MatchIndex == Index)
            {
                FoundDriver = SystemDriverRegistryEntries[DriverIndex].Driver;
            }
            MatchIndex = MatchIndex + 1;
        }
        DriverIndex = DriverIndex + 1;
    }

    if (NULL_PTR == FoundDriver)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Driver = FoundDriver;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDriverRegistryCheckBlockDevice(IN CONST BLOCK_DEVICE *Driver)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"CheckBlockDevice: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (sizeof(*Driver) != Driver->Header.StructSize)
    {
        LOG_ERROR(u"CheckBlockDevice: %u bytes, expected %u", (UINT64)Driver->Header.StructSize, (UINT64)sizeof(*Driver));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"HandleInterrupt", (VIRTUAL_ADDRESS)Driver->Header.HandleInterrupt, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"SubmitIdentify", (VIRTUAL_ADDRESS)Driver->Operations.SubmitIdentify, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"GetUnit", (VIRTUAL_ADDRESS)Driver->Operations.GetUnit, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"SubmitRead", (VIRTUAL_ADDRESS)Driver->Operations.SubmitRead, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"SubmitWrite", (VIRTUAL_ADDRESS)Driver->Operations.SubmitWrite, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"SubmitFlush", (VIRTUAL_ADDRESS)Driver->Operations.SubmitFlush, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDriverRegistryCheckPartitionScheme(IN CONST PARTITION_SCHEME *Driver)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"CheckPartitionScheme: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (sizeof(*Driver) != Driver->Header.StructSize)
    {
        LOG_ERROR(u"CheckPartitionScheme: %u bytes, expected %u", (UINT64)Driver->Header.StructSize, (UINT64)sizeof(*Driver));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((HandoffNone != Driver->Header.Handoff) || (0 == Driver->FirstSectorCount))
    {
        LOG_ERROR(u"CheckPartitionScheme: %s has handoff class %u and needs %u first sectors", Driver->Header.Name, (UINT64)Driver->Header.Handoff, Driver->FirstSectorCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"FindEntries", (VIRTUAL_ADDRESS)Driver->Operations.FindEntries, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"CheckEntries", (VIRTUAL_ADDRESS)Driver->Operations.CheckEntries, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"GetPartition", (VIRTUAL_ADDRESS)Driver->Operations.GetPartition, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDriverRegistryCheckFileSystem(IN CONST FILE_SYSTEM *Driver)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"CheckFileSystem: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (sizeof(*Driver) != Driver->Header.StructSize)
    {
        LOG_ERROR(u"CheckFileSystem: %u bytes, expected %u", (UINT64)Driver->Header.StructSize, (UINT64)sizeof(*Driver));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((HandoffNone != Driver->Header.Handoff) || (0 == Driver->ProbeByteCount))
    {
        LOG_ERROR(u"CheckFileSystem: %s has handoff class %u and probes %u bytes", Driver->Header.Name, (UINT64)Driver->Header.Handoff, (UINT64)Driver->ProbeByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Probe", (VIRTUAL_ADDRESS)Driver->Probe, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Open", (VIRTUAL_ADDRESS)Driver->Operations.Open, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Close", (VIRTUAL_ADDRESS)Driver->Operations.Close, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheckEntryPoint(u"Read", (VIRTUAL_ADDRESS)Driver->Operations.Read, TRUE);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDriverRegistryCheckEntryPoint(IN CONST CHAR16 *Name, IN VIRTUAL_ADDRESS EntryPoint, IN BOOLEAN IsRequired)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Name)
    {
        LOG_ERROR(u"CheckEntryPoint: name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == EntryPoint) && (TRUE == IsRequired))
    {
        LOG_ERROR(u"CheckEntryPoint: %s is missing", Name);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != EntryPoint) && ((EntryPoint < (VIRTUAL_ADDRESS)KernelImageTextStart) || (EntryPoint >= (VIRTUAL_ADDRESS)KernelImageTextEnd)))
    {
        LOG_ERROR(u"CheckEntryPoint: %s at %x is outside the kernel's code", Name, EntryPoint);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}
