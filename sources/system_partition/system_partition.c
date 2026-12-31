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

#include "system_partition.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_heap.h"
#include "system_slab.h"
#include "system_driver_instance.h"
#include "system_driver_registry.h"
#include "system_driver_slot.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_PARTITION"

/* What one SystemBlockRead can take */
#define SYSTEM_PARTITION_READ_SECTOR_LIMIT  (0xFFFFFFFFULL)

#define SYSTEM_PARTITION_NAME_LENGTH        (sizeof(((PARTITION *)NULL_PTR)->Name) / sizeof(CHAR16))

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_PARTITION_SCHEME SYSTEM_PARTITION_SCHEME;

/* One started partition scheme driver */
typedef struct _SYSTEM_PARTITION_SCHEME
{
    SYSTEM_PARTITION_SCHEME *Next;
    UINT64 FirstSectorCount;
    UINT16 SlotIndex;
} SYSTEM_PARTITION_SCHEME;

/* Owns both sector buffers in Disk */
typedef struct _SYSTEM_PARTITION_TABLE
{
    RESOURCE_ID Device;
    PARTITION_DISK Disk;
    UINT16 SlotIndex;
} SYSTEM_PARTITION_TABLE;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemPartitionSchemeRecordCache = NULL_PTR;

static SYSTEM_PARTITION_SCHEME *SystemPartitionSchemes = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

/* Borrows the instance and enters it. Every success needs one SystemPartitionLeaveScheme */
static STATUS API SystemPartitionEnterScheme
(
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    OUT VOID **Self,
    OUT CONST PARTITION_SCHEME **Scheme,
    IN UINT16 SlotIndex,
    IN SYSTEM_DRIVER_VERB Verb
);

static STATUS API SystemPartitionLeaveScheme(IN OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex);

static STATUS API SystemPartitionStartScheme(IN CONST DRIVER_HEADER *Driver);

/* Sectors comes from the heap, the caller frees it */
static STATUS API SystemPartitionReadSectors(OUT CONST UINT8 **Sectors, IN CONST SYSTEM_PARTITION_TABLE *Table, IN UINT64 Lba, IN UINT64 SectorCount);

static STATUS API SystemPartitionFreeSectors(IN OUT SYSTEM_PARTITION_TABLE *Table);

static STATUS API SystemPartitionFindEntries(OUT UINT64 *EntryLba, OUT UINT64 *EntrySectorCount, IN CONST PARTITION_DISK *Disk, IN UINT16 SlotIndex);

static STATUS API SystemPartitionCheckEntries(IN CONST PARTITION_DISK *Disk, IN UINT16 SlotIndex);

/* Fills Table when the scheme knows the disk, otherwise leaves it without sectors */
static STATUS API SystemPartitionTryScheme(IN OUT SYSTEM_PARTITION_TABLE *Table, IN CONST SYSTEM_PARTITION_SCHEME *Scheme);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPartitionInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemPartitionSchemeRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemPartitionSchemeRecordCache, KernelArena, u"PARTITION_SCHEME", sizeof(SYSTEM_PARTITION_SCHEME));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the scheme record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemPartitionStart(VOID)
{
    STATUS Status = E_OK;
    STATUS StepStatus = E_OK;
    STATUS FirstFailure = E_OK;
    CONST DRIVER_HEADER *Driver = NULL_PTR;
    UINT64 DriverIndex = 0;

    if (NULL_PTR == SystemPartitionSchemeRecordCache)
    {
        LOG_ERROR(u"Start: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != SystemPartitionSchemes)
    {
        LOG_ERROR(u"Start: already started");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    while (E_OK == Status)
    {
        Driver = NULL_PTR;
        Status = SystemDriverRegistryGetByIndex(&Driver, InterfaceTypePartitionScheme, DriverIndex);
        if (E_OK == Status)
        {
            StepStatus = SystemPartitionStartScheme(Driver);
            if (E_OK != StepStatus)
            {
                LOG_ERROR(u"Start: going on without %s, status %x", Driver->Name, StepStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = StepStatus;
                }
            }
            DriverIndex = DriverIndex + 1;
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"Start: reading scheme driver %u failed with status %x", DriverIndex, Status);
        goto Cleanup;
    }

    Status = FirstFailure;

Cleanup:
    return Status;
}

STATUS API SystemPartitionOpenTable(OUT SYSTEM_PARTITION_TABLE **Table, IN CONST RESOURCE_ID *Device)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_PARTITION_TABLE *NewTable = NULL_PTR;
    SYSTEM_PARTITION_SCHEME *Scheme = NULL_PTR;
    BLOCK_UNIT_INFORMATION Information;
    BOOLEAN IsFound = FALSE;

    if (NULL_PTR == SystemPartitionSchemeRecordCache)
    {
        LOG_ERROR(u"OpenTable: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Table) || (NULL_PTR == Device))
    {
        LOG_ERROR(u"OpenTable: table output %x or device %x is NULL", (UINT64)Table, (UINT64)Device);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Table)
    {
        LOG_ERROR(u"OpenTable: table output is not NULL on entry: %x", (UINT64)*Table);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&Information, 0, sizeof(Information));
    Status = SystemBlockGetUnit(&Information, Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"OpenTable: no information for device %x, status %x", Device->Value, Status);
        goto Cleanup;
    }

    Status = SystemHeapAllocate((VOID **)&NewTable, sizeof(*NewTable));
    if (E_OK != Status)
    {
        LOG_ERROR(u"OpenTable: allocating the table failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(NewTable, 0, sizeof(*NewTable));
    MemoryCopy(&NewTable->Device, Device, sizeof(NewTable->Device));
    NewTable->Disk.SectorCount = Information.SectorCount;
    NewTable->Disk.SectorByteCount = Information.SectorByteCount;

    Scheme = SystemPartitionSchemes;
    while ((NULL_PTR != Scheme) && (E_OK == Status) && (FALSE == IsFound))
    {
        Status = SystemPartitionTryScheme(NewTable, Scheme);
        if (E_OK == Status)
        {
            IsFound = TRUE;
        }
        else if (E_NOT_SUPPORTED == Status)
        {
            Scheme = Scheme->Next;
            Status = E_OK;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"OpenTable: reading the table of device %x failed with status %x", Device->Value, Status);
        goto Cleanup;
    }

    if (FALSE == IsFound)
    {
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *Table = NewTable;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != NewTable)
        {
            FreeStatus = SystemHeapFree((VOID **)&NewTable);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"OpenTable: freeing the table failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

STATUS API SystemPartitionGetPartition(IN CONST SYSTEM_PARTITION_TABLE *Table, OUT PARTITION *Partition, IN UINT64 Index)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    VOID *Self = NULL_PTR;
    CONST PARTITION_SCHEME *Scheme = NULL_PTR;

    if ((NULL_PTR == Table) || (NULL_PTR == Partition))
    {
        LOG_ERROR(u"GetPartition: table %x or partition output %x is NULL", (UINT64)Table, (UINT64)Partition);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPartitionEnterScheme(&Instance, &Self, &Scheme, Table->SlotIndex, SystemDriverVerbPartitionGetPartition);
    if (E_OK != Status)
    {
        LOG_ERROR(u"GetPartition: entering slot %u failed with status %x", (UINT64)Table->SlotIndex, Status);
        goto Cleanup;
    }

    Status = Scheme->Operations.GetPartition(Self, Partition, &Table->Disk, Index);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"GetPartition: %s failed at partition %u with status %x", Scheme->Header.Name, Index, Status);
        goto Cleanup;
    }

    if ((0 == Partition->SectorCount) || (Partition->FirstLba >= Table->Disk.SectorCount) || (Partition->SectorCount > (Table->Disk.SectorCount - Partition->FirstLba)))
    {
        LOG_ERROR(u"GetPartition: %s gives %u sectors from %u on a disk of %u", Scheme->Header.Name, Partition->SectorCount, Partition->FirstLba, Table->Disk.SectorCount);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

    if (0 != Partition->Name[SYSTEM_PARTITION_NAME_LENGTH - 1])
    {
        LOG_ERROR(u"GetPartition: %s gives partition %u a name without an end", Scheme->Header.Name, Index);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemPartitionLeaveScheme(&Instance, Table->SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"GetPartition: leaving slot %u failed with status %x", (UINT64)Table->SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

STATUS API SystemPartitionCloseTable(IN OUT SYSTEM_PARTITION_TABLE **Table)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;

    if ((NULL_PTR == Table) || (NULL_PTR == *Table))
    {
        LOG_ERROR(u"CloseTable: table pointer or table is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    FreeStatus = SystemPartitionFreeSectors(*Table);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"CloseTable: freeing the sectors failed with status %x", FreeStatus);
        if (E_OK == Status)
        {
            Status = FreeStatus;
        }
    }

    FreeStatus = SystemHeapFree((VOID **)Table);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"CloseTable: freeing the table failed with status %x", FreeStatus);
        if (E_OK == Status)
        {
            Status = FreeStatus;
        }
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemPartitionEnterScheme
(
    OUT SYSTEM_DRIVER_INSTANCE **Instance,
    OUT VOID **Self,
    OUT CONST PARTITION_SCHEME **Scheme,
    IN UINT16 SlotIndex,
    IN SYSTEM_DRIVER_VERB Verb
)
{
    STATUS Status = E_OK;
    STATUS ReleaseStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *NewInstance = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;

    if ((NULL_PTR == Instance) || (NULL_PTR == Self) || (NULL_PTR == Scheme))
    {
        LOG_ERROR(u"EnterScheme: instance %x, self %x or scheme output %x is NULL", (UINT64)Instance, (UINT64)Self, (UINT64)Scheme);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR != *Instance) || (NULL_PTR != *Self) || (NULL_PTR != *Scheme))
    {
        LOG_ERROR(u"EnterScheme: instance %x, self %x or scheme output %x is not NULL on entry", (UINT64)*Instance, (UINT64)*Self, (UINT64)*Scheme);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverSlotAcquire(&NewInstance, SlotIndex, InterfaceTypePartitionScheme);
    if (E_OK != Status)
    {
        LOG_ERROR(u"EnterScheme: slot %u cannot serve, status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(NewInstance, Verb, Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"EnterScheme: entering instance %x failed with status %x", (UINT64)NewInstance, Status);
        goto Cleanup;
    }

    *Scheme = (CONST PARTITION_SCHEME *)Driver;
    *Instance = NewInstance;
    NewInstance = NULL_PTR;

Cleanup:
    if (NULL_PTR != NewInstance)
    {
        ReleaseStatus = SystemDriverSlotRelease(SlotIndex, &NewInstance);
        if (E_OK != ReleaseStatus)
        {
            LOG_ERROR(u"EnterScheme: releasing slot %u failed with status %x", (UINT64)SlotIndex, ReleaseStatus);
            if (E_OK == Status)
            {
                Status = ReleaseStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemPartitionLeaveScheme(IN OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS ReleaseStatus = E_OK;

    if ((NULL_PTR == Instance) || (NULL_PTR == *Instance))
    {
        LOG_ERROR(u"LeaveScheme: instance pointer or instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ReleaseStatus = SystemDriverInstanceLeave(*Instance);
    if (E_OK != ReleaseStatus)
    {
        LOG_ERROR(u"LeaveScheme: leaving instance %x failed with status %x", (UINT64)*Instance, ReleaseStatus);
        if (E_OK == Status)
        {
            Status = ReleaseStatus;
        }
    }

    ReleaseStatus = SystemDriverSlotRelease(SlotIndex, Instance);
    if (E_OK != ReleaseStatus)
    {
        LOG_ERROR(u"LeaveScheme: releasing slot %u failed with status %x", (UINT64)SlotIndex, ReleaseStatus);
        if (E_OK == Status)
        {
            Status = ReleaseStatus;
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemPartitionStartScheme(IN CONST DRIVER_HEADER *Driver)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_PARTITION_SCHEME *Scheme = NULL_PTR;
    SYSTEM_PARTITION_SCHEME **Link = NULL_PTR;
    UINT16 SlotIndex = 0;

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"StartScheme: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (InterfaceTypePartitionScheme != Driver->InterfaceType)
    {
        LOG_ERROR(u"StartScheme: %s is not a partition scheme", Driver->Name);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemPartitionSchemeRecordCache, (VOID **)&Scheme);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartScheme: allocating the scheme record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotCreate(&SlotIndex, Driver->InterfaceType, NULL_PTR);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartScheme: creating a slot for %s failed with status %x", Driver->Name, Status);
        goto Cleanup;
    }

    Status = SystemDriverSlotCommit(SlotIndex, Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"StartScheme: starting %s in slot %u failed with status %x", Driver->Name, (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    MemorySet(Scheme, 0, sizeof(*Scheme));
    Scheme->SlotIndex = SlotIndex;
    Scheme->FirstSectorCount = ((CONST PARTITION_SCHEME *)Driver)->FirstSectorCount;

    Link = &SystemPartitionSchemes;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }
    *Link = Scheme;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != Scheme)
        {
            FreeStatus = SystemSlabFree(SystemPartitionSchemeRecordCache, (VOID **)&Scheme);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"StartScheme: freeing the scheme record failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

static STATUS API SystemPartitionReadSectors(OUT CONST UINT8 **Sectors, IN CONST SYSTEM_PARTITION_TABLE *Table, IN UINT64 Lba, IN UINT64 SectorCount)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    UINT8 *Buffer = NULL_PTR;

    if ((NULL_PTR == Sectors) || (NULL_PTR == Table))
    {
        LOG_ERROR(u"ReadSectors: sectors output %x or table %x is NULL", (UINT64)Sectors, (UINT64)Table);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Sectors)
    {
        LOG_ERROR(u"ReadSectors: sectors output is not NULL on entry: %x", (UINT64)*Sectors);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == SectorCount) || (SectorCount > SYSTEM_PARTITION_READ_SECTOR_LIMIT))
    {
        LOG_ERROR(u"ReadSectors: %u sectors cannot be read at once", SectorCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemHeapAllocate((VOID **)&Buffer, SectorCount * Table->Disk.SectorByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadSectors: no memory for %u sectors of %u bytes, status %x", SectorCount, (UINT64)Table->Disk.SectorByteCount, Status);
        goto Cleanup;
    }

    Status = SystemBlockRead(Buffer, &Table->Device, Lba, SectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadSectors: reading %u sectors from %u failed with status %x", SectorCount, Lba, Status);
        goto Cleanup;
    }

    *Sectors = Buffer;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != Buffer)
        {
            FreeStatus = SystemHeapFree((VOID **)&Buffer);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"ReadSectors: freeing the buffer failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

static STATUS API SystemPartitionFreeSectors(IN OUT SYSTEM_PARTITION_TABLE *Table)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;

    if (NULL_PTR == Table)
    {
        LOG_ERROR(u"FreeSectors: table is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Table->Disk.FirstSectors)
    {
        FreeStatus = SystemHeapFree((VOID **)&Table->Disk.FirstSectors);
        if (E_OK != FreeStatus)
        {
            LOG_ERROR(u"FreeSectors: freeing the first sectors failed with status %x", FreeStatus);
            if (E_OK == Status)
            {
                Status = FreeStatus;
            }
        }
    }

    if (NULL_PTR != Table->Disk.EntrySectors)
    {
        FreeStatus = SystemHeapFree((VOID **)&Table->Disk.EntrySectors);
        if (E_OK != FreeStatus)
        {
            LOG_ERROR(u"FreeSectors: freeing the entry sectors failed with status %x", FreeStatus);
            if (E_OK == Status)
            {
                Status = FreeStatus;
            }
        }
    }

    Table->Disk.EntrySectorCount = 0;

Cleanup:
    return Status;
}

static STATUS API SystemPartitionFindEntries(OUT UINT64 *EntryLba, OUT UINT64 *EntrySectorCount, IN CONST PARTITION_DISK *Disk, IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    VOID *Self = NULL_PTR;
    CONST PARTITION_SCHEME *Scheme = NULL_PTR;

    if ((NULL_PTR == EntryLba) || (NULL_PTR == EntrySectorCount) || (NULL_PTR == Disk))
    {
        LOG_ERROR(u"FindEntries: entry sector %x, sector count %x or disk %x is NULL", (UINT64)EntryLba, (UINT64)EntrySectorCount, (UINT64)Disk);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPartitionEnterScheme(&Instance, &Self, &Scheme, SlotIndex, SystemDriverVerbPartitionFindEntries);
    if (E_OK != Status)
    {
        LOG_ERROR(u"FindEntries: entering slot %u failed with status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = Scheme->Operations.FindEntries(Self, EntryLba, EntrySectorCount, Disk);
    if (E_NOT_SUPPORTED == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"FindEntries: %s failed with status %x", Scheme->Header.Name, Status);
        goto Cleanup;
    }

    if ((0 == *EntrySectorCount) || (*EntryLba >= Disk->SectorCount) || (*EntrySectorCount > (Disk->SectorCount - *EntryLba)))
    {
        LOG_ERROR(u"FindEntries: %s asks for %u sectors from %u on a disk of %u", Scheme->Header.Name, *EntrySectorCount, *EntryLba, Disk->SectorCount);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemPartitionLeaveScheme(&Instance, SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"FindEntries: leaving slot %u failed with status %x", (UINT64)SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemPartitionCheckEntries(IN CONST PARTITION_DISK *Disk, IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    VOID *Self = NULL_PTR;
    CONST PARTITION_SCHEME *Scheme = NULL_PTR;

    if (NULL_PTR == Disk)
    {
        LOG_ERROR(u"CheckEntries: disk is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPartitionEnterScheme(&Instance, &Self, &Scheme, SlotIndex, SystemDriverVerbPartitionCheckEntries);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CheckEntries: entering slot %u failed with status %x", (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = Scheme->Operations.CheckEntries(Self, Disk);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CheckEntries: %s refuses the entries with status %x", Scheme->Header.Name, Status);
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        LeaveStatus = SystemPartitionLeaveScheme(&Instance, SlotIndex);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"CheckEntries: leaving slot %u failed with status %x", (UINT64)SlotIndex, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemPartitionTryScheme(IN OUT SYSTEM_PARTITION_TABLE *Table, IN CONST SYSTEM_PARTITION_SCHEME *Scheme)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    UINT64 EntryLba = 0;
    UINT64 EntrySectorCount = 0;

    if ((NULL_PTR == Table) || (NULL_PTR == Scheme))
    {
        LOG_ERROR(u"TryScheme: table %x or scheme %x is NULL", (UINT64)Table, (UINT64)Scheme);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Scheme->FirstSectorCount >= Table->Disk.SectorCount)
    {
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemPartitionReadSectors(&Table->Disk.FirstSectors, Table, 0, Scheme->FirstSectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"TryScheme: reading the first %u sectors failed with status %x", Scheme->FirstSectorCount, Status);
        goto Cleanup;
    }

    Status = SystemPartitionFindEntries(&EntryLba, &EntrySectorCount, &Table->Disk, Scheme->SlotIndex);
    if (E_NOT_SUPPORTED == Status)
    {
        goto Cleanup;
    }
    if (E_OK != Status)
    {
        LOG_ERROR(u"TryScheme: finding the entries failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemPartitionReadSectors(&Table->Disk.EntrySectors, Table, EntryLba, EntrySectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"TryScheme: reading the entries failed with status %x", Status);
        goto Cleanup;
    }

    Table->Disk.EntrySectorCount = EntrySectorCount;
    Status = SystemPartitionCheckEntries(&Table->Disk, Scheme->SlotIndex);
    if (E_OK != Status)
    {
        LOG_ERROR(u"TryScheme: checking the entries failed with status %x", Status);
        goto Cleanup;
    }

    Table->SlotIndex = Scheme->SlotIndex;

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != Table)
        {
            FreeStatus = SystemPartitionFreeSectors(Table);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"TryScheme: freeing the sectors failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}
