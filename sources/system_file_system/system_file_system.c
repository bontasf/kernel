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
#include "system_driver_instance.h"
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

/* No empty part and no "." or "..". A driver never has to deal with them */
static STATUS API SystemFileSystemCheckPath(IN CONST FILE_SYSTEM_PATH *Path);

/* Borrows the instance and enters it. Every success needs one SystemFileSystemLeave */
static STATUS API SystemFileSystemEnter
(
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    OUT VOID **Self,
    OUT CONST FILE_SYSTEM **Driver,
    OUT DRIVER_CONTEXT *Context,
    IN UINT16 SlotIndex,
    IN SYSTEM_DRIVER_VERB Verb
);

static STATUS API SystemFileSystemLeave(IN OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex);

/* One call into the driver each. Context says which instance knows the cookie */
static STATUS API SystemFileSystemCallOpen
(
    OUT DRIVER_CONTEXT *Context,
    OUT DRIVER_COOKIE *Cookie,
    OUT FILE_SYSTEM_OBJECT_INFORMATION *Information,
    IN UINT16 SlotIndex,
    IN CONST FILE_SYSTEM_PATH *Path
);

/* E_OBJECT_STALE when the slot has another instance now */
static STATUS API SystemFileSystemCallRead
(
    OUT VOID *Destination,
    OUT UINT64 *ByteCountDone,
    IN CONST SYSTEM_OBJECT_OWNER *Owner,
    IN UINT64 Offset,
    IN UINT64 ByteCount
);

static STATUS API SystemFileSystemCallClose(IN CONST SYSTEM_OBJECT_OWNER *Owner);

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

STATUS API SystemFileSystemFindSlot(OUT UINT16 *SlotIndex, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;
    SYSTEM_FILE_SYSTEM *FileSystem = NULL_PTR;

    if (NULL_PTR == SystemFileSystemRecordCache)
    {
        LOG_ERROR(u"FindSlot: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == SlotIndex) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"FindSlot: slot output %x or volume %x is NULL", (UINT64)SlotIndex, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    FileSystem = SystemFileSystems;
    while ((NULL_PTR != FileSystem) && (FileSystem->Volume != Volume))
    {
        FileSystem = FileSystem->Next;
    }

    if (NULL_PTR == FileSystem)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *SlotIndex = FileSystem->SlotIndex;

Cleanup:
    return Status;
}

STATUS API SystemFileSystemOpen(OUT OBJECT_ID *Object, OUT FILE_SYSTEM_OBJECT_INFORMATION *Information, IN UINT16 SlotIndex, IN CONST FILE_SYSTEM_PATH *Path)
{
    STATUS Status = E_OK;
    STATUS UndoStatus = E_OK;
    OBJECT_ID NewObject;
    SYSTEM_OBJECT_OWNER Owner;
    FILE_SYSTEM_OBJECT_INFORMATION NewInformation;
    BOOLEAN IsCreated = FALSE;
    BOOLEAN IsOpened = FALSE;

    if ((NULL_PTR == Object) || (NULL_PTR == Information) || (NULL_PTR == Path))
    {
        LOG_ERROR(u"Open: object output %x, information output %x or path %x is NULL", (UINT64)Object, (UINT64)Information, (UINT64)Path);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"Open: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemFileSystemCheckPath(Path);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Open: the path is not usable, status %x", Status);
        goto Cleanup;
    }

    Status = SystemObjectCreate(&NewObject, SlotIndex, Path->Text, Path->Length * sizeof(*Path->Text));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Open: creating the object failed with status %x", Status);
        goto Cleanup;
    }

    IsCreated = TRUE;
    Owner.SlotIndex = SlotIndex;
    Status = SystemFileSystemCallOpen(&Owner.Context, &Owner.Cookie, &NewInformation, Owner.SlotIndex, Path);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"Open: slot %u did not open the file, status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    IsOpened = TRUE;

    Status = SystemObjectSetOwner(&NewObject, &Owner.Context, &Owner.Cookie);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Open: making object %u live failed with status %x", NewObject.Value, Status);
        goto Cleanup;
    }

    MemoryCopy(Object, &NewObject, sizeof(*Object));
    MemoryCopy(Information, &NewInformation, sizeof(*Information));

Cleanup:
    if (E_OK != Status)
    {
        if (TRUE == IsOpened)
        {
            UndoStatus = SystemFileSystemCallClose(&Owner);
            if (E_OK != UndoStatus)
            {
                LOG_ERROR(u"Open: closing the file again failed with status %x", UndoStatus);
            }
        }

        if (TRUE == IsCreated)
        {
            UndoStatus = SystemObjectDestroy(&NewObject);
            if (E_OK != UndoStatus)
            {
                LOG_ERROR(u"Open: destroying object %u failed with status %x", NewObject.Value, UndoStatus);
            }
        }
    }

    return Status;
}

STATUS API SystemFileSystemRead(OUT VOID *Destination, OUT UINT64 *ByteCountDone, IN CONST OBJECT_ID *Object, IN UINT64 Offset, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;
    STATUS ReleaseStatus = E_OK;
    SYSTEM_OBJECT_OWNER Owner;
    BOOLEAN IsAcquired = FALSE;

    if ((NULL_PTR == Destination) || (NULL_PTR == ByteCountDone) || (NULL_PTR == Object))
    {
        LOG_ERROR(u"Read: destination %x, byte count output %x or object %x is NULL", (UINT64)Destination, (UINT64)ByteCountDone, (UINT64)Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *ByteCountDone = 0;

    Status = SystemObjectAcquire(&Owner, Object);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: object %u cannot be used, status %x", Object->Value, Status);
        goto Cleanup;
    }

    IsAcquired = TRUE;

    Status = SystemFileSystemCallRead(Destination, ByteCountDone, &Owner, Offset, ByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: reading %u bytes from %u of object %u failed with status %x", ByteCount, Offset, Object->Value, Status);
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsAcquired)
    {
        ReleaseStatus = SystemObjectRelease(Object);
        if (E_OK != ReleaseStatus)
        {
            LOG_ERROR(u"Read: releasing object %u failed with status %x", Object->Value, ReleaseStatus);
            if (E_OK == Status)
            {
                Status = ReleaseStatus;
            }
        }
    }

    return Status;
}

STATUS API SystemFileSystemClose(IN CONST OBJECT_ID *Object)
{
    STATUS Status = E_OK;
    STATUS StepStatus = E_OK;
    SYSTEM_OBJECT_OWNER Owner;

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"Close: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectBeginClose(&Owner, Object);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Close: object %u cannot be closed, status %x", Object->Value, Status);
        goto Cleanup;
    }

    StepStatus = SystemFileSystemCallClose(&Owner);
    if (E_OK != StepStatus)
    {
        LOG_ERROR(u"Close: slot %u did not close object %u, status %x", (UINT64)Owner.SlotIndex, Object->Value, StepStatus);
        if (E_OK == Status)
        {
            Status = StepStatus;
        }
    }

    StepStatus = SystemObjectDestroy(Object);
    if (E_OK != StepStatus)
    {
        LOG_ERROR(u"Close: destroying object %u failed with status %x", Object->Value, StepStatus);
        if (E_OK == Status)
        {
            Status = StepStatus;
        }
    }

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

static STATUS API SystemFileSystemCheckPath(IN CONST FILE_SYSTEM_PATH *Path)
{
    STATUS Status = E_OK;
    UINT64 PartStart = 0;
    UINT64 PartLength = 0;

    if (NULL_PTR == Path)
    {
        LOG_ERROR(u"CheckPath: path is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Path->Text) || (0 == Path->Length))
    {
        LOG_ERROR(u"CheckPath: the path has text %x and %u characters", (UINT64)Path->Text, Path->Length);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 Index = 0; (Index <= Path->Length) && (E_OK == Status); Index ++)
    {
        if ((Index == Path->Length) || (FILE_SYSTEM_PATH_SEPARATOR == Path->Text[Index]))
        {
            PartLength = Index - PartStart;
            if
            (
                (0 == PartLength) ||
                ((1 == PartLength) && (u'.' == Path->Text[PartStart])) ||
                ((2 == PartLength) && (u'.' == Path->Text[PartStart]) && (u'.' == Path->Text[PartStart + 1]))
            )
            {
                LOG_ERROR(u"CheckPath: the part at character %u is empty, \".\" or \"..\"", PartStart);
                Status = E_INVALID_PARAMETER;
            }

            PartStart = Index + 1;
        }
    }

    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemFileSystemEnter
(
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    OUT VOID **Self,
    OUT CONST FILE_SYSTEM **Driver,
    OUT DRIVER_CONTEXT *Context,
    IN UINT16 SlotIndex,
    IN SYSTEM_DRIVER_VERB Verb
)
{
    STATUS Status = E_OK;
    STATUS ReleaseStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *NewInstance = NULL_PTR;
    CONST DRIVER_HEADER *Header = NULL_PTR;

    if ((NULL_PTR == Instance) || (NULL_PTR == Self) || (NULL_PTR == Driver) || (NULL_PTR == Context))
    {
        LOG_ERROR(u"Enter: instance %x, self %x, driver %x or context output %x is NULL", (UINT64)Instance, (UINT64)Self, (UINT64)Driver, (UINT64)Context);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR != *Instance) || (NULL_PTR != *Self) || (NULL_PTR != *Driver))
    {
        LOG_ERROR(u"Enter: instance %x, self %x or driver output %x is not NULL on entry", (UINT64)*Instance, (UINT64)*Self, (UINT64)*Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotAcquire(&NewInstance, SlotIndex, InterfaceTypeFileSystem);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Enter: slot %u cannot serve, status %x", (UINT64)SlotIndex, Status);
        if (E_NOT_FOUND == Status)
        {
            Status = E_NO_DEVICE;
        }
        goto Cleanup;
    }

    Status = SystemDriverInstanceGetInformation(NewInstance, Context, NULL_PTR, NULL_PTR, NULL_PTR);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Enter: no information for instance %x, status %x", (UINT64)NewInstance, Status);
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(NewInstance, Verb, Self, &Header);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Enter: entering instance %x failed with status %x", (UINT64)NewInstance, Status);
        goto Cleanup;
    }

    *Driver = (CONST FILE_SYSTEM *)Header;
    *Instance = NewInstance;
    NewInstance = NULL_PTR;

Cleanup:
    if (NULL_PTR != NewInstance)
    {
        ReleaseStatus = SystemDriverSlotRelease(SlotIndex, &NewInstance);
        if (E_OK != ReleaseStatus)
        {
            LOG_ERROR(u"Enter: releasing slot %u failed with status %x", (UINT64)SlotIndex, ReleaseStatus);
            if (E_OK == Status)
            {
                Status = ReleaseStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemFileSystemLeave(IN OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS StepStatus = E_OK;

    if ((NULL_PTR == Instance) || (NULL_PTR == *Instance))
    {
        LOG_ERROR(u"Leave: instance pointer or instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    StepStatus = SystemDriverInstanceLeave(*Instance);
    if (E_OK != StepStatus)
    {
        LOG_ERROR(u"Leave: leaving instance %x failed with status %x", (UINT64)*Instance, StepStatus);
        if (E_OK == Status)
        {
            Status = StepStatus;
        }
    }

    StepStatus = SystemDriverSlotRelease(SlotIndex, Instance);
    if (E_OK != StepStatus)
    {
        LOG_ERROR(u"Leave: releasing slot %u failed with status %x", (UINT64)SlotIndex, StepStatus);
        if (E_OK == Status)
        {
            Status = StepStatus;
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemFileSystemCallOpen
(
    OUT DRIVER_CONTEXT *Context,
    OUT DRIVER_COOKIE *Cookie,
    OUT FILE_SYSTEM_OBJECT_INFORMATION *Information,
    IN UINT16 SlotIndex,
    IN CONST FILE_SYSTEM_PATH *Path
)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    VOID *Self = NULL_PTR;
    CONST FILE_SYSTEM *Driver = NULL_PTR;

    if ((NULL_PTR == Context) || (NULL_PTR == Cookie) || (NULL_PTR == Information))
    {
        LOG_ERROR(u"CallOpen: context %x, cookie %x or information output %x is NULL", (UINT64)Context, (UINT64)Cookie, (UINT64)Information);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Path)
    {
        LOG_ERROR(u"CallOpen: path is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemFileSystemEnter(&Instance, &Self, &Driver, Context, SlotIndex, SystemDriverVerbFileSystemOpen);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CallOpen: entering slot %u failed with status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = Driver->Operations.Open(Self, Cookie, Information, Path);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"CallOpen: %s failed with status %x", Driver->Header.Name, Status);
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemFileSystemLeave(&Instance, SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"CallOpen: leaving slot %u failed with status %x", (UINT64)SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemFileSystemCallRead
(
    OUT VOID *Destination,
    OUT UINT64 *ByteCountDone,
    IN CONST SYSTEM_OBJECT_OWNER *Owner,
    IN UINT64 Offset,
    IN UINT64 ByteCount
)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    DRIVER_CONTEXT Context;
    UINT64 DriverByteCount = 0;
    VOID *Self = NULL_PTR;
    CONST FILE_SYSTEM *Driver = NULL_PTR;

    if ((NULL_PTR == Destination) || (NULL_PTR == ByteCountDone) || (NULL_PTR == Owner))
    {
        LOG_ERROR(u"CallRead: destination %x, byte count output %x or owner %x is NULL", (UINT64)Destination, (UINT64)ByteCountDone, (UINT64)Owner);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemFileSystemEnter(&Instance, &Self, &Driver, &Context, Owner->SlotIndex, SystemDriverVerbFileSystemRead);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CallRead: entering slot %u failed with status %x", (UINT64)Owner->SlotIndex, Status);
        goto Cleanup;
    }

    if (Owner->Context.Value != Context.Value)
    {
        LOG_ERROR(u"CallRead: the file was opened by instance %u, slot %u now has %u", Owner->Context.Value, (UINT64)Owner->SlotIndex, Context.Value);
        Status = E_OBJECT_STALE;
        goto Cleanup;
    }

    Status = Driver->Operations.Read(Self, Destination, &DriverByteCount, &Owner->Cookie, Offset, ByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CallRead: %s failed with status %x", Driver->Header.Name, Status);
        goto Cleanup;
    }

    if (DriverByteCount > ByteCount)
    {
        LOG_ERROR(u"CallRead: %s says it read %u bytes, asked were %u", Driver->Header.Name, DriverByteCount, ByteCount);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

    *ByteCountDone = DriverByteCount;

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemFileSystemLeave(&Instance, Owner->SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"CallRead: leaving slot %u failed with status %x", (UINT64)Owner->SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemFileSystemCallClose(IN CONST SYSTEM_OBJECT_OWNER *Owner)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    DRIVER_CONTEXT Context;
    VOID *Self = NULL_PTR;
    CONST FILE_SYSTEM *Driver = NULL_PTR;

    if (NULL_PTR == Owner)
    {
        LOG_ERROR(u"CallClose: owner is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemFileSystemEnter(&Instance, &Self, &Driver, &Context, Owner->SlotIndex, SystemDriverVerbFileSystemClose);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CallClose: entering slot %u failed with status %x", (UINT64)Owner->SlotIndex, Status);
        goto Cleanup;
    }

    if (Owner->Context.Value == Context.Value)
    {
        Status = Driver->Operations.Close(Self, &Owner->Cookie);
        if (E_OK != Status)
        {
            LOG_ERROR(u"CallClose: %s failed with status %x", Driver->Header.Name, Status);
            goto Cleanup;
        }
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemFileSystemLeave(&Instance, Owner->SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"CallClose: leaving slot %u failed with status %x", (UINT64)Owner->SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}
