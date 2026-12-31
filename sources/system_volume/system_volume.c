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

#include "system_volume.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_slab.h"
#include "system_block.h"
#include "system_partition.h"
#include "system_storage_manager.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_VOLUME"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_VOLUME
{
    SYSTEM_VOLUME *Next;
    RESOURCE_ID Device;

    /* On the disk, where sector 0 of the volume lies */
    UINT64 FirstLba;

    SYSTEM_VOLUME_INFORMATION Information;
} SYSTEM_VOLUME;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemVolumeRecordCache = NULL_PTR;

static SYSTEM_VOLUME *SystemVolumes = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemVolumeCreate(IN CONST RESOURCE_ID *Device, IN CONST PARTITION *Partition);

/* One volume per partition. A disk without a partition table gives none */
static STATUS API SystemVolumeAddDisk(IN CONST RESOURCE_ID *Device, IN UINT64 DiskIndex);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVolumeInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemVolumeRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemVolumeRecordCache, KernelArena, u"VOLUME", sizeof(SYSTEM_VOLUME));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the volume record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemVolumeStart(VOID)
{
    STATUS Status = E_OK;
    STATUS DiskStatus = E_OK;
    STATUS FirstFailure = E_OK;
    RESOURCE_ID Device;
    BLOCK_UNIT_INFORMATION Information;
    UINT64 DiskIndex = 0;

    if (NULL_PTR == SystemVolumeRecordCache)
    {
        LOG_ERROR(u"Start: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != SystemVolumes)
    {
        LOG_ERROR(u"Start: already started");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    while (E_OK == Status)
    {
        MemorySet(&Device, 0, sizeof(Device));
        MemorySet(&Information, 0, sizeof(Information));
        Status = SystemStorageManagerGetUnit(&Device, &Information, DiskIndex);
        if (E_OK == Status)
        {
            DiskStatus = SystemVolumeAddDisk(&Device, DiskIndex);
            if (E_OK != DiskStatus)
            {
                LOG_ERROR(u"Start: volumes of disk %u are missing, status %x", DiskIndex, DiskStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = DiskStatus;
                }
            }
            DiskIndex = DiskIndex + 1;
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"Start: finding disk %u failed with status %x", DiskIndex, Status);
        goto Cleanup;
    }

    Status = FirstFailure;

Cleanup:
    return Status;
}

STATUS API SystemVolumeGetByIndex(OUT CONST SYSTEM_VOLUME **Volume, IN UINT64 Index)
{
    STATUS Status = E_OK;
    CONST SYSTEM_VOLUME *FoundVolume = NULL_PTR;
    UINT64 RemainingCount = 0;

    if (NULL_PTR == Volume)
    {
        LOG_ERROR(u"GetByIndex: volume output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Volume)
    {
        LOG_ERROR(u"GetByIndex: volume output is not NULL on entry: %x", (UINT64)*Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    RemainingCount = Index;
    FoundVolume = SystemVolumes;
    while ((NULL_PTR != FoundVolume) && (RemainingCount != 0))
    {
        FoundVolume = FoundVolume->Next;
        RemainingCount = RemainingCount - 1;
    }

    if (NULL_PTR == FoundVolume)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Volume = FoundVolume;

Cleanup:
    return Status;
}

STATUS API SystemVolumeGetInformation(OUT SYSTEM_VOLUME_INFORMATION *Information, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == Information) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"GetInformation: information output %x or volume %x is NULL", (UINT64)Information, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemoryCopy(Information, &Volume->Information, sizeof(*Information));

Cleanup:
    return Status;
}

STATUS API SystemVolumeRead(OUT VOID *Destination, IN CONST SYSTEM_VOLUME *Volume, IN UINT64 Sector, IN UINT32 SectorCount)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == Destination) || (NULL_PTR == Volume))
    {
        LOG_ERROR(u"Read: destination %x or volume %x is NULL", (UINT64)Destination, (UINT64)Volume);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == SectorCount) || (Sector >= Volume->Information.SectorCount) || (SectorCount > (Volume->Information.SectorCount - Sector)))
    {
        LOG_ERROR(u"Read: %u sectors from %u do not lie inside a volume of %u", (UINT64)SectorCount, Sector, Volume->Information.SectorCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemBlockRead(Destination, &Volume->Device, Volume->FirstLba + Sector, SectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: reading %u sectors from %u failed with status %x", (UINT64)SectorCount, Sector, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemVolumeCreate(IN CONST RESOURCE_ID *Device, IN CONST PARTITION *Partition)
{
    STATUS Status = E_OK;
    SYSTEM_VOLUME *NewVolume = NULL_PTR;
    SYSTEM_VOLUME **Link = NULL_PTR;
    BLOCK_UNIT_INFORMATION Disk;

    if ((NULL_PTR == Device) || (NULL_PTR == Partition))
    {
        LOG_ERROR(u"Create: device %x or partition %x is NULL", (UINT64)Device, (UINT64)Partition);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&Disk, 0, sizeof(Disk));
    Status = SystemBlockGetUnit(&Disk, Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no information for device %x, status %x", Device->Value, Status);
        goto Cleanup;
    }

    if ((0 == Partition->SectorCount) || (Partition->FirstLba >= Disk.SectorCount) || (Partition->SectorCount > (Disk.SectorCount - Partition->FirstLba)))
    {
        LOG_ERROR(u"Create: %u sectors from %u do not lie inside a disk of %u", Partition->SectorCount, Partition->FirstLba, Disk.SectorCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemVolumeRecordCache, (VOID **)&NewVolume);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the volume record failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(NewVolume, 0, sizeof(*NewVolume));
    MemoryCopy(&NewVolume->Device, Device, sizeof(NewVolume->Device));
    NewVolume->FirstLba = Partition->FirstLba;
    NewVolume->Information.SectorCount = Partition->SectorCount;
    NewVolume->Information.SectorByteCount = Disk.SectorByteCount;
    MemoryCopy(&NewVolume->Information.Type, &Partition->Type, sizeof(NewVolume->Information.Type));
    MemoryCopy(&NewVolume->Information.UniqueIdentifier, &Partition->UniqueIdentifier, sizeof(NewVolume->Information.UniqueIdentifier));

    Link = &SystemVolumes;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }

    *Link = NewVolume;

Cleanup:
    return Status;
}

static STATUS API SystemVolumeAddDisk(IN CONST RESOURCE_ID *Device, IN UINT64 DiskIndex)
{
    STATUS Status = E_OK;
    STATUS StepStatus = E_OK;
    STATUS FirstFailure = E_OK;
    SYSTEM_PARTITION_TABLE *Table = NULL_PTR;
    PARTITION Partition;
    UINT64 Index = 0;

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"AddDisk: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPartitionOpenTable(&Table, Device);
    if (E_NOT_SUPPORTED == Status)
    {
        LOG_INFO(u"Disk %u has no partition table", DiskIndex);
        Status = E_OK;
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"AddDisk: opening the table of disk %u failed with status %x", DiskIndex, Status);
        goto Cleanup;
    }

    while (E_OK == Status)
    {
        MemorySet(&Partition, 0, sizeof(Partition));
        Status = SystemPartitionGetPartition(Table, &Partition, Index);
        if (E_OK == Status)
        {
            LOG_INFO(u"Disk %u, partition %u: \"%s\", sectors %u to %u", DiskIndex, Index, Partition.Name, Partition.FirstLba, Partition.FirstLba + Partition.SectorCount - 1);
            StepStatus = SystemVolumeCreate(Device, &Partition);
            if (E_OK != StepStatus)
            {
                LOG_ERROR(u"AddDisk: no volume for partition %u of disk %u, status %x", Index, DiskIndex, StepStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = StepStatus;
                }
            }
            Index = Index + 1;
        }
    }

    if (E_NOT_FOUND != Status)
    {
        LOG_ERROR(u"AddDisk: reading partition %u of disk %u failed with status %x", Index, DiskIndex, Status);
        goto Cleanup;
    }

    LOG_INFO(u"Partitions on disk %u: %u", DiskIndex, Index);
    Status = FirstFailure;

Cleanup:
    if (NULL_PTR != Table)
    {
        StepStatus = SystemPartitionCloseTable(&Table);
        if (E_OK != StepStatus)
        {
            LOG_ERROR(u"AddDisk: closing the table of disk %u failed with status %x", DiskIndex, StepStatus);
            if (E_OK == Status)
            {
                Status = StepStatus;
            }
        }
    }

    return Status;
}
