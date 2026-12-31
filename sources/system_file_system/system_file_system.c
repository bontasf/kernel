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

#include "system_file_system.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_heap.h"
#include "system_slab.h"
#include "system_driver_registry.h"
#include "system_driver_slot.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_FILE_SYSTEM"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_FILE_SYSTEM SYSTEM_FILE_SYSTEM;

/* One volume whose file system driver serves */
typedef struct _SYSTEM_FILE_SYSTEM
{
    SYSTEM_FILE_SYSTEM *Next;
    CONST SYSTEM_VOLUME *Volume;
    UINT16 SlotIndex;
} SYSTEM_FILE_SYSTEM;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemFileSystemRecordCache = NULL_PTR;

static SYSTEM_FILE_SYSTEM *SystemFileSystems = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

/* Every volume gets an instance of its own */
static STATUS API SystemFileSystemStartVolume(IN CONST FILE_SYSTEM *Driver, IN CONST SYSTEM_VOLUME *Volume);

/* Reads the first bytes of the volume and shows them to one driver */
static STATUS API SystemFileSystemAskDriver(IN CONST FILE_SYSTEM *Driver, IN CONST SYSTEM_VOLUME *Volume);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemFileSystemInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemFileSystemRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemFileSystemRecordCache, KernelArena, u"FILE_SYSTEM", sizeof(SYSTEM_FILE_SYSTEM));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the file system record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemFileSystemStart(VOID)
{
    STATUS Status = E_OK;
    STATUS ProbeStatus = E_OK;
    STATUS FirstFailure = E_OK;
    CONST SYSTEM_VOLUME *Volume = NULL_PTR;
    CONST FILE_SYSTEM *Driver = NULL_PTR;
    UINT64 VolumeIndex = 0;

    if (NULL_PTR == SystemFileSystemRecordCache)
    {
        LOG_ERROR(u"Start: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != SystemFileSystems)
    {
        LOG_ERROR(u"Start: already started");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    while (E_OK == Status)
    {
        Volume = NULL_PTR;
        Driver = NULL_PTR;
        Status = SystemVolumeGetByIndex(&Volume, VolumeIndex);
        if (E_OK == Status)
        {
            ProbeStatus = SystemFileSystemProbe(&Driver, Volume);
            if (E_OK == ProbeStatus)
            {
                LOG_INFO(u"Volume %u: %s", VolumeIndex, Driver->Header.Name);
                ProbeStatus = SystemFileSystemStartVolume(Driver, Volume);
                if (E_OK != ProbeStatus)
                {
                    LOG_ERROR(u"Start: going on without volume %u, status %x", VolumeIndex, ProbeStatus);
                    if (E_OK == FirstFailure)
                    {
                        FirstFailure = ProbeStatus;
                    }
                }
            }
            else if (E_NOT_SUPPORTED  == ProbeStatus)
            {
                LOG_INFO(u"Volume %u has no file system this kernel knows", VolumeIndex);
            }
            else
            {
                LOG_ERROR(u"Start: probing volume %u failed with status %x", VolumeIndex, ProbeStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = ProbeStatus;
                }
            }
            VolumeIndex = VolumeIndex + 1;
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"Start: finding volume %u failed with status %x", VolumeIndex, Status);
        goto Cleanup;
    }

    Status = FirstFailure;

Cleanup:
    return Status;
}

STATUS API SystemFileSystemProbe(OUT CONST FILE_SYSTEM **Driver, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;
    CONST DRIVER_HEADER *Candidate = NULL_PTR;
    UINT64 DriverIndex = 0;
    BOOLEAN IsFound = FALSE;

    if ((NULL_PTR == Driver) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"Probe: driver output %x or volume %x is NULL", (UINT64)Driver, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Driver)
    {
        LOG_ERROR(u"Probe: driver output is not NULL on entry: %x", (UINT64)*Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while ((E_OK == Status) && (FALSE == IsFound))
    {
        Candidate = NULL_PTR;
        Status = SystemDriverRegistryGetByIndex(&Candidate, InterfaceTypeFileSystem, DriverIndex);
        if (E_OK == Status)
        {
            Status = SystemFileSystemAskDriver((CONST FILE_SYSTEM *)Candidate, Volume);
            if (E_OK == Status)
            {
                IsFound = TRUE;
            }
            else if (E_NOT_SUPPORTED == Status)
            {
                DriverIndex = DriverIndex + 1;
                Status = E_OK;
            }
            else
            {
                LOG_ERROR(u"Probe: asking %s failed with status %x", Candidate->Name, Status);
            }
        }
        else if (E_NOT_FOUND == Status)
        {
            Status = E_NOT_SUPPORTED;
        }
        else
        {
            LOG_ERROR(u"Probe: reading driver %u failed with status %x", DriverIndex, Status);
        }
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *Driver = (CONST FILE_SYSTEM *)Candidate;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemFileSystemStartVolume(IN CONST FILE_SYSTEM *Driver, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_FILE_SYSTEM *FileSystem = NULL_PTR;
    SYSTEM_FILE_SYSTEM **Link = NULL_PTR;
    UINT16 SlotIndex = 0;

    if ((NULL_PTR == Driver) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"StartVolume: driver %x or volume %x is NULL", (UINT64)Driver, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemFileSystemRecordCache, (VOID **)&FileSystem);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartVolume: allocating the file system record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotCreate(&SlotIndex, InterfaceTypeFileSystem, NULL_PTR);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartVolume: creating a slot for %s failed with status %x", Driver->Header.Name, Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotSetVolume(SlotIndex, Volume);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartVolume: giving the volume to slot %u failed with status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotCommit(SlotIndex, &Driver->Header);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartVolume: starting %s in slot %u failed with status %x", Driver->Header.Name, (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    MemorySet(FileSystem, 0, sizeof(*FileSystem));
    FileSystem->SlotIndex = SlotIndex;
    FileSystem->Volume = Volume;

    Link = &SystemFileSystems;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }

    *Link = FileSystem;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != FileSystem)
        {
            FreeStatus = SystemSlabFree(SystemFileSystemRecordCache, (VOID **)&FileSystem);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"StartVolume: freeing the file system record failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

static STATUS API SystemFileSystemAskDriver(IN CONST FILE_SYSTEM *Driver, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_VOLUME_INFORMATION Information;
    FILE_SYSTEM_VOLUME VolumeView;
    UINT64 SectorCount = 0;
    UINT8 *Buffer = NULL_PTR;

    if ((NULL_PTR == Driver) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"AskDriver: driver %x or volume %x is NULL", (UINT64)Driver, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheck(&Driver->Header);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AskDriver: the descriptor at %x is not usable, status %x", (UINT64)Driver, Status);
        goto Cleanup;
    }

    MemorySet(&Information, 0, sizeof(Information));
    Status = SystemVolumeGetInformation(&Information, Volume);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AskDriver: no information for the volume, status %x", Status);
        goto Cleanup;
    }

    SectorCount = (((UINT64)Driver->ProbeByteCount + Information.SectorByteCount) - 1) / Information.SectorByteCount;
    if (SectorCount > Information.SectorCount)
    {
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemHeapAllocate((VOID **)&Buffer, SectorCount * Information.SectorByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AskDriver: no memory for %u sectors, status %x", SectorCount, Status);
        goto Cleanup;
    }

    Status = SystemVolumeRead(Buffer, Volume, 0, (UINT32)SectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AskDriver: reading the first %u sectors failed with status %x", SectorCount, Status);
        goto Cleanup;
    }

    MemorySet(&VolumeView, 0, sizeof(VolumeView));
    VolumeView.SectorCount = Information.SectorCount;
    VolumeView.SectorByteCount = Information.SectorByteCount;
    VolumeView.FirstByteCount = Driver->ProbeByteCount;
    VolumeView.FirstBytes = Buffer;

    Status = Driver->Probe(&VolumeView);

Cleanup:
    if (NULL_PTR != Buffer)
    {
        FreeStatus = SystemHeapFree((VOID **)&Buffer);
        if (E_OK != FreeStatus)
        {
            LOG_ERROR(u"AskDriver: freeing the buffer failed with status %x", FreeStatus);
            if (E_OK == Status)
            {
                Status = FreeStatus;
            }
        }
    }

    return Status;
}
