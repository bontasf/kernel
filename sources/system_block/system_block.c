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

#include "system_block.h"

#include "status.h"
#include "utils.h"
#include "system_memory_types.h"
#include "system_slab.h"
#include "system_completion.h"
#include "system_driver_slot.h"
#include "system_time.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_BLOCK"

#define SYSTEM_BLOCK_REQUEST_TIME_LIMIT_NANOSECONDS (30ULL * 1000000000ULL)

#define SYSTEM_BLOCK_DEVICE_SLOT_SHIFT              (48)
#define SYSTEM_BLOCK_DEVICE_UNIT_SHIFT              (32)

#define SYSTEM_BLOCK_DEVICE_SLOT_MASK               (0xFFFF000000000000)
#define SYSTEM_BLOCK_DEVICE_UNIT_MASK               (0x0000FFFF00000000)

#define SYSTEM_BLOCK_LAST_UNIT                      (0xFFFF)
#define SYSTEM_BLOCK_LAST_GENERATION                (0xFFFFFFFF)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_BLOCK_UNIT SYSTEM_BLOCK_UNIT;

typedef struct _SYSTEM_BLOCK_UNIT
{
    SYSTEM_BLOCK_UNIT *Next;
    RESOURCE_ID Device;
    BLOCK_UNIT_INFORMATION Information;
} SYSTEM_BLOCK_UNIT;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemBlockUnitRecordCache = NULL_PTR;

static SYSTEM_BLOCK_UNIT *SystemBlockUnits = NULL_PTR;

/* Generation 0 does not exist */
static UINT32 SystemBlockLastGeneration = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemBlockIdentifyUnit(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT STATUS *Result, IN UINT32 Unit);

static STATUS API SystemBlockSubmitIdentify(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT32 Unit, IN UINT64 Tag);

static STATUS API SystemBlockReadUnit(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT BLOCK_UNIT_INFORMATION *Information, IN UINT32 Unit);

static STATUS API SystemBlockAddUnit(IN CONST BLOCK_UNIT_INFORMATION *Information, IN UINT16 SlotIndex, IN UINT32 Unit);

static STATUS API SystemBlockCreateRequestBuffer(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT64 LargestRequestByteCount, IN UINT64 LargestSectorByteCount);

static STATUS API SystemBlockSubmitRead
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    IN UINT32 Unit,
    IN UINT64 Lba,
    IN UINT32 SectorCount,
    IN CONST DRIVER_DMA_VIEW *Buffer,
    IN UINT64 Tag
);

/* IsUnanswered: the driver still has the request and the buffer, so its instance has to end */
static STATUS API SystemBlockReadPiece
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT BOOLEAN *IsUnanswered,
    IN UINT32 Unit,
    IN UINT64 Lba,
    IN UINT32 SectorCount,
    IN CONST DRIVER_DMA_VIEW *Buffer,
    IN UINT64 TimeLimitNanoseconds
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemBlockInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemBlockUnitRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemBlockUnitRecordCache, KernelArena, u"BLKU", sizeof(SYSTEM_BLOCK_UNIT));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the unit record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemBlockIdentifyUnits(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT UINT32 *UnitCount, IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS Result = E_OK;
    STATUS ForgetStatus = E_OK;
    BOOLEAN NeedsForget = FALSE;
    BOOLEAN IsSearchFinished = FALSE;
    UINT32 UnitIndex = 0;
    UINT32 NewUnitCount = 0;
    UINT64 RequestByteCount = 0;
    UINT64 LargestRequestByteCount = 0;
    UINT64 LargestSectorByteCount = 0;
    BLOCK_UNIT_INFORMATION Information;

    if (NULL_PTR == SystemBlockUnitRecordCache)
    {
        LOG_ERROR(u"IdentifyUnits: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Instance) || (NULL_PTR == UnitCount))
    {
        LOG_ERROR(u"IdentifyUnits: instance or unit count output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *UnitCount)
    {
        LOG_ERROR(u"IdentifyUnits: unit count output is not 0 on entry: %u", (UINT64)*UnitCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"IdentifyUnits: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    NeedsForget = TRUE;
    while ((E_OK == Status) && (FALSE == IsSearchFinished))
    {
        if (UnitIndex > SYSTEM_BLOCK_LAST_UNIT)
        {
            LOG_ERROR(u"IdentifyUnits: the driver of slot %u has no last unit", (UINT64)SlotIndex);
            Status = E_DRIVER_FAULT;
        }
        else
        {
            Result = E_OK;
            Status = SystemBlockIdentifyUnit(Instance, &Result, UnitIndex);
            if (E_OK == Status)
            {
                if (E_OK == Result)
                {
                    MemorySet(&Information, 0, sizeof(Information));
                    Result = SystemBlockReadUnit(Instance, &Information, UnitIndex);
                }

                if (E_OK == Result)
                {
                    Status = SystemBlockAddUnit(&Information, SlotIndex, UnitIndex);
                    NewUnitCount = NewUnitCount + 1;

                    RequestByteCount = (UINT64)Information.MaximumSectorsPerRequest * Information.SectorByteCount;
                    if (RequestByteCount > LargestRequestByteCount)
                    {
                        LargestRequestByteCount = RequestByteCount;
                    }

                    if (Information.SectorByteCount > LargestSectorByteCount)
                    {
                        LargestSectorByteCount = Information.SectorByteCount;
                    }
                }
                else
                {
                    LOG_ERROR(u"IdentifyUnits: slot %u goes on without unit %u, status %x", (UINT64)SlotIndex, (UINT64)UnitIndex, Result);
                }

                if (E_OK == Status)
                {
                    UnitIndex = UnitIndex + 1;
                }
            }
            else if (E_NOT_FOUND == Status)
            {
                IsSearchFinished = TRUE;
                Status = E_OK;
            }
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"IdentifyUnits: slot %u failed at unit %u with status %x", (UINT64)SlotIndex, (UINT64)UnitIndex, Status);
        goto Cleanup;
    }

    if (0 != NewUnitCount)
    {
        Status = SystemBlockCreateRequestBuffer(Instance, LargestRequestByteCount, LargestSectorByteCount);
        if (E_OK != Status)
        {
            LOG_ERROR(u"IdentifyUnits: no request buffer for slot %u, status %x", (UINT64)SlotIndex, Status);
            goto Cleanup;
        }
    }

    *UnitCount = NewUnitCount;

Cleanup:
    if ((E_OK != Status) && (TRUE == NeedsForget))
    {
        ForgetStatus = SystemBlockForgetUnits(SlotIndex);
        if (E_OK != ForgetStatus)
        {
            LOG_ERROR(u"IdentifyUnits: forgetting the units of slot %u failed with status %x", (UINT64)SlotIndex, ForgetStatus);
        }
    }

    return Status;
}

STATUS API SystemBlockForgetUnits(IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_BLOCK_UNIT **Link = NULL_PTR;
    SYSTEM_BLOCK_UNIT *Unit = NULL_PTR;

    if (NULL_PTR == SystemBlockUnitRecordCache)
    {
        LOG_ERROR(u"ForgetUnits: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"ForgetUnits: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Link = &SystemBlockUnits;
    while ((NULL_PTR != *Link) && (NULL_PTR == Unit))
    {
        if (SlotIndex == ((*Link)->Device.Value >> SYSTEM_BLOCK_DEVICE_SLOT_SHIFT))
        {
            Unit = *Link;
            *Link = (*Link)->Next;

            FreeStatus = SystemSlabFree(SystemBlockUnitRecordCache, (VOID **)&Unit);
            if (E_OK != FreeStatus)
            {
                if (E_OK == Status)
                {
                    Status = FreeStatus;
                }
            }
        }
        else
        {
            Link = &(*Link)->Next;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"ForgetUnits: freeing a unit record of slot %u failed with status %x", (UINT64)SlotIndex, FreeStatus);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemBlockFindUnit(OUT RESOURCE_ID *Device, IN UINT16 SlotIndex, IN UINT32 Index)
{
    STATUS Status = E_OK;
    SYSTEM_BLOCK_UNIT **Link = NULL_PTR;
    SYSTEM_BLOCK_UNIT *FoundUnit = NULL_PTR;
    UINT64 UnitIndex = 0;

    if (NULL_PTR == SystemBlockUnitRecordCache)
    {
        LOG_ERROR(u"FindUnit: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"FindUnit: device output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != Device->Value)
    {
        LOG_ERROR(u"FindUnit: device output is not 0 on entry: %x", Device->Value);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Link = &SystemBlockUnits;
    while ((NULL_PTR != *Link) && (NULL_PTR == FoundUnit))
    {
        if (SlotIndex == ((*Link)->Device.Value >> SYSTEM_BLOCK_DEVICE_SLOT_SHIFT))
        {
            if (Index == UnitIndex)
            {
                FoundUnit = *Link;
            }
            else
            {
                UnitIndex ++;
            }
        }

        Link = &(*Link)->Next;
    }

    if (NULL_PTR == FoundUnit)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    MemoryCopy(Device, &FoundUnit->Device, sizeof(*Device));

Cleanup:
    return Status;
}

STATUS API SystemBlockGetUnit(OUT BLOCK_UNIT_INFORMATION *Information, IN CONST RESOURCE_ID *Device)
{
    STATUS Status = E_OK;
    SYSTEM_BLOCK_UNIT **Link = NULL_PTR;
    SYSTEM_BLOCK_UNIT *FoundUnit = NULL_PTR;

    if (NULL_PTR == SystemBlockUnitRecordCache)
    {
        LOG_ERROR(u"GetUnit: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Information) || (NULL_PTR == Device))
    {
        LOG_ERROR(u"GetUnit: information output or device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Link = &SystemBlockUnits;
    while ((NULL_PTR != *Link) && (NULL_PTR == FoundUnit))
    {
        if (Device->Value == (*Link)->Device.Value)
        {
            FoundUnit = *Link;
        }

        Link = &(*Link)->Next;
    }

    if (NULL_PTR == FoundUnit)
    {
        LOG_ERROR(u"GetUnit: %x is not a unit", Device->Value);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    MemoryCopy(Information, &FoundUnit->Information, sizeof(*Information));

Cleanup:
    return Status;
}

STATUS API SystemBlockRead(OUT VOID *Destination, IN CONST RESOURCE_ID *Device, IN UINT64 Lba, IN UINT32 SectorCount)
{
    STATUS Status = E_OK;
    STATUS SlotStatus = E_OK;
    UINT16 SlotIndex = 0;
    UINT16 UnitIndex = 0;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    BLOCK_UNIT_INFORMATION Information;
    DRIVER_DMA_VIEW Buffer;
    UINT64 LargestPiece = 0;
    UINT64 TimeLimit = 0;
    UINT64 DoneCount = 0;
    UINT64 Piece = 0;
    BOOLEAN IsUnanswered = FALSE;

    if (NULL_PTR == SystemBlockUnitRecordCache)
    {
        LOG_ERROR(u"Read: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Destination) || (NULL_PTR == Device))
    {
        LOG_ERROR(u"Read: destination or device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SectorCount)
    {
        LOG_ERROR(u"Read: sector count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    SlotIndex = (Device->Value & SYSTEM_BLOCK_DEVICE_SLOT_MASK) >> SYSTEM_BLOCK_DEVICE_SLOT_SHIFT;
    UnitIndex = (Device->Value & SYSTEM_BLOCK_DEVICE_UNIT_MASK) >> SYSTEM_BLOCK_DEVICE_UNIT_SHIFT;

    Status = SystemDriverSlotAcquire(&Instance, SlotIndex, InterfaceTypeBlockDevice);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: slot %u of device %x cannot serve, status %x", (UINT64)SlotIndex, Device->Value, Status);
        goto Cleanup;
    }

    MemorySet(&Information, 0, sizeof(Information));
    Status = SystemBlockGetUnit(&Information, Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: no information for device %x, status %x", Device->Value, Status);
        goto Cleanup;
    }

    if ((Lba >= Information.SectorCount) || (SectorCount > (Information.SectorCount - Lba)))
    {
        LOG_ERROR(u"Read: %u sectors from %u do not lie inside the %u of device %x", (UINT64)SectorCount, Lba, Information.SectorCount, Device->Value);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&Buffer, 0, sizeof(Buffer));
    Status = SystemDriverInstanceGetRequestBuffer(Instance, &Buffer);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: no request buffer for device %x, status %x", Device->Value, Status);
        goto Cleanup;
    }

    LargestPiece = Information.MaximumSectorsPerRequest;
    if (LargestPiece > Buffer.ByteCount / Information.SectorByteCount)
    {
        LargestPiece = Buffer.ByteCount / Information.SectorByteCount;
    }

    TimeLimit = SYSTEM_BLOCK_REQUEST_TIME_LIMIT_NANOSECONDS;
    if ((0 != Information.RequestTimeLimitNanoseconds) && (TimeLimit > Information.RequestTimeLimitNanoseconds))
    {
        TimeLimit = Information.RequestTimeLimitNanoseconds;
    }

    while ((E_OK == Status) && (DoneCount < SectorCount))
    {
        Piece = SectorCount - DoneCount;
        if (Piece > LargestPiece)
        {
            Piece = LargestPiece;
        }

        Status = SystemBlockReadPiece(Instance, &IsUnanswered, UnitIndex, Lba + DoneCount, Piece, &Buffer, TimeLimit);
        if (E_OK == Status)
        {
            MemoryCopy((UINT8 *)Destination + (DoneCount * Information.SectorByteCount), (VOID *)Buffer.VirtualAddress, Piece * Information.SectorByteCount);
            DoneCount = DoneCount + Piece;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"Read: device %x failed at sector %u with status %x", Device->Value, Lba + DoneCount, Status);
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Instance)
    {
        SlotStatus = SystemDriverSlotRelease(SlotIndex, &Instance);
        if (E_OK != SlotStatus)
        {
            LOG_ERROR(u"Read: releasing slot %u failed with status %x", (UINT64)SlotIndex, SlotStatus);
            if (E_OK == Status)
            {
                Status = SlotStatus;
            }
        }
    }

    if (TRUE == IsUnanswered)
    {
        LOG_ERROR(u"Read: the driver of slot %u did not answer, its instance ends", (UINT64)SlotIndex);
        SlotStatus = SystemDriverSlotEnd(SlotIndex);
        if (E_OK != SlotStatus)
        {
            LOG_ERROR(u"Read: ending slot %u failed with status %x", (UINT64)SlotIndex, SlotStatus);
        }
    }

    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemBlockIdentifyUnit(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT STATUS *Result, IN UINT32 Unit)
{
    STATUS Status = E_OK;
    STATUS RetireStatus = E_OK;
    SYSTEM_COMPLETION *Completion = NULL_PTR;
    UINT64 Tag = 0;
    UINT64 Nanoseconds = 0;

    if ((NULL_PTR == Instance) || (NULL_PTR == Result))
    {
        LOG_ERROR(u"IdentifyUnit: instance or result output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (E_OK != *Result)
    {
        LOG_ERROR(u"IdentifyUnit: result output is not E_OK on entry: %x", *Result);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemCompletionCreate(&Completion, &Tag, Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"IdentifyUnit: creating a completion for unit %u failed with status %x", (UINT64)Unit, Status);
        goto Cleanup;
    }

    Status = SystemTimeGetNanoseconds(&Nanoseconds);
    if (E_OK != Status)
    {
        LOG_ERROR(u"IdentifyUnit: reading the clock failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemBlockSubmitIdentify(Instance, Unit, Tag);
    if (E_OK != Status)
    {
        goto Cleanup;
    }


    Status = SystemCompletionWait(Completion, Result, Nanoseconds + SYSTEM_BLOCK_REQUEST_TIME_LIMIT_NANOSECONDS);
    if (E_OK != Status)
    {
        LOG_ERROR(u"IdentifyUnit: waiting for unit %u failed with status %x", (UINT64)Unit, Status);
        goto Cleanup;
    }

Cleanup:
    if (NULL_PTR != Completion)
    {
        RetireStatus = SystemCompletionRetire(&Completion);
        if (E_OK != RetireStatus)
        {
            LOG_ERROR(u"IdentifyUnit: retiring tag %u failed with status %x", Tag, RetireStatus);
        }

        if (E_OK == Status)
        {
            Status = RetireStatus;
        }
    }

    return Status;
}

static STATUS API SystemBlockSubmitIdentify(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT32 Unit, IN UINT64 Tag)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    BOOLEAN IsEntered = FALSE;
    VOID *Self = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"SubmitIdentify: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == Tag)
    {
        LOG_ERROR(u"SubmitIdentify: tag 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Instance, SystemDriverVerbBlockSubmitIdentify, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SubmitIdentify: entering instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

    IsEntered = TRUE;

    if (InterfaceTypeBlockDevice != Driver->InterfaceType)
    {
        LOG_ERROR(u"SubmitIdentify: %s is not a block driver", Driver->Name);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = ((CONST BLOCK_DEVICE *)Driver)->Operations.SubmitIdentify(Self, Unit, Tag);
    if ((E_OK != Status) && (E_NOT_FOUND != Status))
    {
        LOG_ERROR(u"SubmitIdentify: %s failed at unit %u with status %x", Driver->Name, (UINT64)Unit, Status);
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Instance);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"SubmitIdentify: leaving instance %x failed with status %x", (UINT64)Instance, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemBlockReadUnit(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT BLOCK_UNIT_INFORMATION *Information, IN UINT32 Unit)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    BOOLEAN IsEntered = FALSE;
    VOID *Self = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;

    if ((NULL_PTR == Instance) || (NULL_PTR == Information))
    {
        LOG_ERROR(u"ReadUnit: instance or information output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Instance, SystemDriverVerbBlockGetUnit, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadUnit: entering instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

    IsEntered = TRUE;

    if (InterfaceTypeBlockDevice != Driver->InterfaceType)
    {
        LOG_ERROR(u"ReadUnit: %s is not a block driver", Driver->Name);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = ((CONST BLOCK_DEVICE *)Driver)->Operations.GetUnit(Self, Information, Unit);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadUnit: %s does not report unit %u, status %x", Driver->Name, (UINT64)Unit, Status);
        goto Cleanup;
    }

    if ((0 == Information->SectorCount) || (0 == Information->SectorByteCount) || (0 == Information->MaximumSectorsPerRequest))
    {
        LOG_ERROR(u"ReadUnit: %s reports unit %u with %u sectors of %u bytes, %u in a request", Driver->Name, (UINT64)Unit, Information->SectorCount, (UINT64)Information->SectorByteCount, (UINT64)Information->MaximumSectorsPerRequest);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Instance);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"ReadUnit: leaving instance %x failed with status %x", (UINT64)Instance, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemBlockAddUnit(IN CONST BLOCK_UNIT_INFORMATION *Information, IN UINT16 SlotIndex, IN UINT32 Unit)
{
    STATUS Status = E_OK;
    SYSTEM_BLOCK_UNIT *NewUnit = NULL_PTR;
    SYSTEM_BLOCK_UNIT **Link = NULL_PTR;

    if (NULL_PTR == Information)
    {
        LOG_ERROR(u"AddUnit: information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Unit > SYSTEM_BLOCK_LAST_UNIT)
    {
        LOG_ERROR(u"AddUnit: unit %u does not fit a resource", (UINT64)Unit);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SYSTEM_BLOCK_LAST_GENERATION == SystemBlockLastGeneration)
    {
        LOG_ERROR(u"AddUnit: all %u generations are used", (UINT64)SYSTEM_BLOCK_LAST_GENERATION);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemBlockUnitRecordCache, (VOID **)&NewUnit);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AddUnit: allocating the unit record failed with status %x", Status);
        goto Cleanup;
    }

    SystemBlockLastGeneration = SystemBlockLastGeneration + 1;
    NewUnit->Device.Value = ((UINT64)SlotIndex << SYSTEM_BLOCK_DEVICE_SLOT_SHIFT) | ((UINT64)Unit << SYSTEM_BLOCK_DEVICE_UNIT_SHIFT) | ((UINT64)SystemBlockLastGeneration);
    MemoryCopy(&NewUnit->Information, Information, sizeof(NewUnit->Information));

    Link = &SystemBlockUnits;
    while (NULL_PTR != *Link)
    {
        Link = &(*Link)->Next;
    }

    *Link = NewUnit;
    LOG_INFO(u"Slot %u unit %u: %u sectors of %u bytes, %u in a request", (UINT64)SlotIndex, (UINT64)Unit, Information->SectorCount, (UINT64)Information->SectorByteCount, (UINT64)Information->MaximumSectorsPerRequest);

Cleanup:
    return Status;
}

static STATUS API SystemBlockCreateRequestBuffer(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT64 LargestRequestByteCount, IN UINT64 LargestSectorByteCount)
{
    STATUS Status = E_OK;
    UINT64 ByteCount = 0;
    UINT64 SmallestByteCount = 0;
    BOOLEAN IsCreatedRequestBuffer = FALSE;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"CreateRequestBuffer: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == LargestSectorByteCount) || (LargestRequestByteCount < LargestSectorByteCount))
    {
        LOG_ERROR(u"CreateRequestBuffer: a request of %u bytes with sectors of %u", LargestRequestByteCount, LargestSectorByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    ByteCount = ALIGN_UP(LargestRequestByteCount, SYSTEM_MEMORY_PAGE_SIZE);
    SmallestByteCount = ALIGN_UP(LargestSectorByteCount, SYSTEM_MEMORY_PAGE_SIZE);
    while ((E_OK == Status) && (FALSE == IsCreatedRequestBuffer))
    {
        Status = SystemDriverInstanceCreateRequestBuffer(Instance, ByteCount);
        if (E_OK == Status)
        {
            IsCreatedRequestBuffer = TRUE;
        }
        else if (((E_OUT_OF_MEMORY == Status) || (E_INVALID_PARAMETER == Status)) && (ByteCount > SmallestByteCount))
        {
            ByteCount = ALIGN_UP(ByteCount / 2, SYSTEM_MEMORY_PAGE_SIZE);
            if (ByteCount < SmallestByteCount)
            {
                ByteCount = SmallestByteCount;
            }
            Status = E_OK;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateRequestBuffer: %u bytes failed with status %x, one sector has %u", ByteCount, Status, LargestSectorByteCount);
        goto Cleanup;
    }

    LOG_INFO(u"Request buffer: %u bytes, the largest request has %u", ByteCount, LargestRequestByteCount);

Cleanup:
    return Status;
}

static STATUS API SystemBlockSubmitRead
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    IN UINT32 Unit,
    IN UINT64 Lba,
    IN UINT32 SectorCount,
    IN CONST DRIVER_DMA_VIEW *Buffer,
    IN UINT64 Tag
)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    BOOLEAN IsEntered = FALSE;
    VOID *Self = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;

    if ((NULL_PTR == Instance) || (NULL_PTR == Buffer))
    {
        LOG_ERROR(u"SubmitRead: instance or buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == SectorCount) || (0 == Tag))
    {
        LOG_ERROR(u"SubmitRead: sector count %u or tag %u is 0", (UINT64)SectorCount, Tag);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Instance, SystemDriverVerbBlockSubmitRead, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SubmitRead: entering instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

    IsEntered = TRUE;

    if (InterfaceTypeBlockDevice != Driver->InterfaceType)
    {
        LOG_ERROR(u"SubmitRead: %s is not a block driver", Driver->Name);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = ((CONST BLOCK_DEVICE *)Driver)->Operations.SubmitRead(Self, Unit, Lba, SectorCount, Buffer, Tag);
    if (E_OK != Status)
    {
        LOG_ERROR(u"SubmitRead: %s refused %u sectors from %u of unit %u, status %x", Driver->Name, (UINT64)SectorCount, Lba, (UINT64)Unit, Status);
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Instance);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"SubmitRead: leaving instance %x failed with status %x", (UINT64)Instance, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}

static STATUS API SystemBlockReadPiece
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT BOOLEAN *IsUnanswered,
    IN UINT32 Unit,
    IN UINT64 Lba,
    IN UINT32 SectorCount,
    IN CONST DRIVER_DMA_VIEW *Buffer,
    IN UINT64 TimeLimitNanoseconds
)
{
    STATUS Status = E_OK;
    STATUS Result = E_OK;
    STATUS RetireStatus = E_OK;
    SYSTEM_COMPLETION *Completion = NULL_PTR;
    UINT64 Tag = 0;
    UINT64 Nanoseconds = 0;

    if ((NULL_PTR == Instance) || (NULL_PTR == IsUnanswered) || (NULL_PTR == Buffer))
    {
        LOG_ERROR(u"ReadPiece: instance, unanswered output or buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (FALSE != *IsUnanswered)
    {
        LOG_ERROR(u"ReadPiece: unanswered output is not FALSE on entry");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == SectorCount) || (0 == TimeLimitNanoseconds))
    {
        LOG_ERROR(u"ReadPiece: sector count %u or time limit %u is 0", (UINT64)SectorCount, TimeLimitNanoseconds);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemCompletionCreate(&Completion, &Tag, Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadPiece: creating a completion for unit %u failed with status %x", (UINT64)Unit, Status);
        goto Cleanup;
    }

    Status = SystemTimeGetNanoseconds(&Nanoseconds);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadPiece: reading the clock failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemBlockSubmitRead(Instance, Unit, Lba, SectorCount, Buffer, Tag);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemCompletionWait(Completion, &Result, Nanoseconds + TimeLimitNanoseconds);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadPiece: waiting for unit %u failed with status %x", (UINT64)Unit, Status);
        *IsUnanswered = TRUE;
        goto Cleanup;
    }

    Status = Result;

Cleanup:
    if (NULL_PTR != Completion)
    {
        RetireStatus = SystemCompletionRetire(&Completion);
        if (E_OK != RetireStatus)
        {
            LOG_ERROR(u"ReadPiece: retiring tag %u failed with status %x", Tag, RetireStatus);
        }

        if (E_OK == Status)
        {
            Status = RetireStatus;
        }
    }

    return Status;
}
