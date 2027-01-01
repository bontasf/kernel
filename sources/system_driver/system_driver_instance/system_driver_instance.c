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

#include "system_driver_instance.h"

#include "status.h"
#include "driver_services.h"
#include "storage/block_device.h"
#include "storage/partition_scheme.h"
#include "storage/file_system.h"
#include "utils.h"
#include "system_memory_types.h"
#include "system_slab.h"
#include "system_virtual_range.h"
#include "system_dma_region.h"
#include "system_log.h"
#include "system_driver_registry.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DRIVER_INSTANCE"

/* Root entries 384 to 447 of the address space, one window of 512 GiB each */
#define SYSTEM_DRIVER_INSTANCE_WINDOW_BASE          (0xFFFFC00000000000ULL)
#define SYSTEM_DRIVER_INSTANCE_WINDOW_SIZE          (1ULL << 39)
#define SYSTEM_DRIVER_INSTANCE_WINDOW_COUNT         (64ULL)

/* A window's quarters: slab arena, large heap buffers, stacks, DMA memory */
#define SYSTEM_DRIVER_INSTANCE_WINDOW_QUARTER_SIZE  (SYSTEM_DRIVER_INSTANCE_WINDOW_SIZE / 4ULL)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef union _SYSTEM_DRIVER_INSTANCE_DESCRIPTOR
{
    DRIVER_HEADER Header;
    BLOCK_DEVICE BlockDevice;
    PARTITION_SCHEME PartitionScheme;
    FILE_SYSTEM FileSystem;
} SYSTEM_DRIVER_INSTANCE_DESCRIPTOR;

typedef struct _SYSTEM_DRIVER_INSTANCE
{
    SYSTEM_DRIVER_INSTANCE *Next;
    DRIVER_CONTEXT Context;
    SYSTEM_DRIVER_INSTANCE_DESCRIPTOR Descriptor;
    VOID *Self;
    SYSTEM_DRIVER_VERB ActiveVerb;
    BOOLEAN IsEnding;
    UINT64 WindowIndex;
    SYSTEM_SLAB_ARENA *Arena;
    SYSTEM_VIRTUAL_RANGE_REGION *HeapRegion;
    SYSTEM_HEAP *Heap;
    SYSTEM_DMA_REGION *DmaArena;
    BOOLEAN IsDma64Bit;
    SYSTEM_DMA_REGION *RequestBuffer;

    /* Set while the instance may have DMA running */
    SYSTEM_DEVICE_CONTEXT *Device;

    /* What a file system reads from */
    CONST SYSTEM_VOLUME *Volume;
} SYSTEM_DRIVER_INSTANCE;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemDriverInstanceRecordCache = NULL_PTR;

static SYSTEM_DRIVER_INSTANCE *SystemDriverInstances = NULL_PTR;

/* One bit per window, set while an instance has it */
static UINT64 SystemDriverInstanceUsedWindows = 0;

static UINT64 SystemDriverInstanceLastContext = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemDriverInstanceCheckInstance(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_DRIVER_INSTANCE *Instance);

static STATUS API SystemDriverInstanceTakeWindow(OUT UINT64 *WindowIndex);

static STATUS API SystemDriverInstanceReclaim(IN SYSTEM_DRIVER_INSTANCE *Instance);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverInstanceInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemDriverInstanceRecordCache)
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

    Status = SystemSlabCacheCreate(&SystemDriverInstanceRecordCache, KernelArena, u"DRVI", sizeof(SYSTEM_DRIVER_INSTANCE));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the instance record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceCreate(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN CONST DRIVER_HEADER *Driver)
{
    STATUS Status = E_OK;
    STATUS UndoStatus = E_OK;
    BOOLEAN NeedsReclaim = FALSE;
    UINT64 WindowIndex = 0;
    VIRTUAL_ADDRESS WindowAddress = 0;
    SYSTEM_DRIVER_INSTANCE *NewInstance = NULL_PTR;

    if (NULL_PTR == SystemDriverInstanceRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Create: instance output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Instance)
    {
        LOG_ERROR(u"Create: instance output is not NULL on entry: %x", (UINT64)*Instance);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Driver)
    {
        LOG_ERROR(u"Create: driver is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverRegistryCheck(Driver);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (Driver->StructSize > sizeof(SYSTEM_DRIVER_INSTANCE_DESCRIPTOR))
    {
        LOG_ERROR(u"Create: a descriptor of %u bytes does not fit the record's %u", (UINT64)Driver->StructSize, (UINT64)sizeof(SYSTEM_DRIVER_INSTANCE_DESCRIPTOR));
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemDriverInstanceRecordCache, (VOID **)&NewInstance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the instance record failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemDriverInstanceTakeWindow(&WindowIndex);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no window for a new instance, status %x", Status);
        UndoStatus = SystemSlabFree(SystemDriverInstanceRecordCache, (VOID **)&NewInstance);
        if (E_OK != UndoStatus)
        {
            LOG_ERROR(u"Create: freeing the instance record failed with status %x", UndoStatus);
        }
        goto Cleanup;
    }

    NeedsReclaim = TRUE;

    MemorySet(NewInstance, 0, sizeof(*NewInstance));
    MemoryCopy(&NewInstance->Descriptor, Driver, Driver->StructSize);
    SystemDriverInstanceLastContext = SystemDriverInstanceLastContext + 1;
    NewInstance->Context.Value = SystemDriverInstanceLastContext;
    NewInstance->WindowIndex = WindowIndex;
    NewInstance->Next = SystemDriverInstances;
    SystemDriverInstances = NewInstance;

    WindowAddress = SYSTEM_DRIVER_INSTANCE_WINDOW_BASE + (WindowIndex * SYSTEM_DRIVER_INSTANCE_WINDOW_SIZE);

    Status = SystemSlabArenaCreate
    (
        &NewInstance->Arena,
        WindowAddress,
        SYSTEM_DRIVER_INSTANCE_WINDOW_QUARTER_SIZE / SYSTEM_MEMORY_PAGE_SIZE
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: creating the arena of window %u failed with status %x", WindowIndex, Status);
        goto Cleanup;
    }

    Status = SystemVirtualRangeRegionCreate
    (
        &NewInstance->HeapRegion,
        WindowAddress + SYSTEM_DRIVER_INSTANCE_WINDOW_QUARTER_SIZE,
        SYSTEM_DRIVER_INSTANCE_WINDOW_QUARTER_SIZE / SYSTEM_MEMORY_PAGE_SIZE
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: creating the heap region of window %u failed with status %x", WindowIndex, Status);
        goto Cleanup;
    }

    Status = SystemHeapCreate
    (
        &NewInstance->Heap,
        NewInstance->Arena,
        NewInstance->HeapRegion
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: creating the heap of window %u failed with status %x", WindowIndex, Status);
        goto Cleanup;
    }

    *Instance = NewInstance;

Cleanup:

    if ((E_OK != Status) && (TRUE == NeedsReclaim))
    {
        UndoStatus = SystemDriverInstanceReclaim(NewInstance);
        if (E_OK != UndoStatus)
        {
            LOG_ERROR(u"Create: reclaiming instance %x failed with status %x", (UINT64)NewInstance, UndoStatus);
        }
    }

    return Status;
}

STATUS API SystemDriverInstancePrepare(IN SYSTEM_DRIVER_INSTANCE *Instance, IN CONST DRIVER_CONFIGURATION *Configuration)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    BOOLEAN IsEntered = FALSE;
    VOID *Self = NULL_PTR;
    VOID *NewSelf = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;
    VIRTUAL_ADDRESS NewSelfAddress = 0;
    VIRTUAL_ADDRESS WindowAddress = 0;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Prepare: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"Prepare", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Configuration)
    {
        LOG_ERROR(u"Prepare: configuration is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Instance->Self)
    {
        LOG_ERROR(u"Prepare: instance %x is already prepared", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Instance, SystemDriverVerbPrepare, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Prepare: entering instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }
    IsEntered = TRUE;

    Status = Driver->Prepare(&NewSelf, Configuration);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Prepare: the driver of instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

    NewSelfAddress = (VIRTUAL_ADDRESS)NewSelf;
    WindowAddress = SYSTEM_DRIVER_INSTANCE_WINDOW_BASE + (Instance->WindowIndex * SYSTEM_DRIVER_INSTANCE_WINDOW_SIZE);
    if ((NewSelfAddress < WindowAddress) || (NewSelfAddress >= WindowAddress + SYSTEM_DRIVER_INSTANCE_WINDOW_SIZE))
    {
        LOG_ERROR(u"Prepare: the driver of instance %x returned Self %x, outside its window", (UINT64)Instance, NewSelfAddress);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

    Instance->Self = NewSelf;

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Instance);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"Prepare: leaving instance %x failed with status %x", (UINT64)Instance, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }
    return Status;
}

STATUS API SystemDriverInstanceAttachDevice(IN SYSTEM_DRIVER_INSTANCE *Instance, IN SYSTEM_DEVICE_CONTEXT *Device)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    VOID *Self = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;
    BOOLEAN IsEntered = FALSE;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"AttachDevice: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"AttachDevice", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Device)
    {
        LOG_ERROR(u"AttachDevice: device is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Instance->Device)
    {
        LOG_ERROR(u"AttachDevice: instance %x already has device %x", (UINT64)Instance, (UINT64)Instance->Device);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance->Descriptor.Header.AttachDevice)
    {
        LOG_ERROR(u"AttachDevice: the driver of instance %x takes no device", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemDeviceContextCutOff(Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AttachDevice: cutting device %x off failed with status %x", (UINT64)Device, Status);
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Instance, SystemDriverVerbAttachDevice, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AttachDevice: entering instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }
    IsEntered = TRUE;

    Instance->Device = Device;
    Status = Driver->AttachDevice(Self);
    if (E_OK != Status)
    {
        LOG_ERROR(u"AttachDevice: the driver of instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Instance);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"AttachDevice: leaving instance %x failed with status %x", (UINT64)Instance, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }
    return Status;
}

STATUS API SystemDriverInstanceEnableDma(IN SYSTEM_DRIVER_INSTANCE *Instance)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"EnableDma: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"EnableDma", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemDriverVerbAttachDevice != Instance->ActiveVerb)
    {
        LOG_ERROR(u"EnableDma: refused for instance %x inside verb %u, only AttachDevice may ask", (UINT64)Instance, (UINT64)Instance->ActiveVerb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance->Device)
    {
        LOG_ERROR(u"EnableDma: instance %x has no device", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemDeviceContextEnableDma(Instance->Device);
    if (E_OK != Status)
    {
        LOG_ERROR(u"EnableDma: turning DMA on for instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceEnter
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    IN SYSTEM_DRIVER_VERB Verb,
    OUT VOID **Self,
    OUT CONST DRIVER_HEADER **Driver
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Enter: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"Enter", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((SystemDriverVerbNone == Verb) || (Verb >= SystemDriverVerbCount))
    {
        LOG_ERROR(u"Enter: %u is not a verb", (UINT64)Verb);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Self) || (NULL_PTR == Driver))
    {
        LOG_ERROR(u"Enter: self or driver output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR != *Self) || (NULL_PTR != *Driver))
    {
        LOG_ERROR(u"Enter: self %x or driver output %x is not NULL on entry", (UINT64)*Self, (UINT64)*Driver);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SystemDriverVerbNone != Instance->ActiveVerb)
    {
        LOG_ERROR(u"Enter: instance %x is inside verb %u, verb %u is refused", (UINT64)Instance, (UINT64)Instance->ActiveVerb, (UINT64)Verb);
        Status = E_BUSY;
        goto Cleanup;
    }

    if ((NULL_PTR == Instance->Self) && (SystemDriverVerbPrepare != Verb))
    {
        LOG_ERROR(u"Enter: instance %x is not prepared, verb %u is refused", (UINT64)Instance, (UINT64)Verb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Instance->ActiveVerb = Verb;
    *Self = Instance->Self;
    *Driver = &Instance->Descriptor.Header;

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceLeave(IN SYSTEM_DRIVER_INSTANCE *Instance)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Leave: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"Leave", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemDriverVerbNone == Instance->ActiveVerb)
    {
        LOG_ERROR(u"Leave: instance %x was not entered", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Instance->ActiveVerb = SystemDriverVerbNone;

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceFromContext(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN CONST DRIVER_CONTEXT *Context)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *CurrentInstance = NULL_PTR;
    SYSTEM_DRIVER_INSTANCE *FoundInstance = NULL_PTR;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"FromContext: instance output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Context)
    {
        LOG_ERROR(u"FromContext: context is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Instance)
    {
        LOG_ERROR(u"FromContext: instance output is not NULL on entry: %x", (UINT64)*Instance);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentInstance = SystemDriverInstances;
    while ((NULL_PTR != CurrentInstance) && (NULL_PTR == FoundInstance))
    {
        if (Context->Value == CurrentInstance->Context.Value)
        {
            FoundInstance = CurrentInstance;
        }
        CurrentInstance = CurrentInstance->Next;
    }

    if (NULL_PTR == FoundInstance)
    {
        LOG_ERROR(u"FromContext: %x is not the context of an instance", Context->Value);
        Status = E_ACCESS_DENIED;
        goto Cleanup;
    }

    if (TRUE == FoundInstance->IsEnding)
    {
        LOG_ERROR(u"FromContext: the instance of context %x is ending", Context->Value);
        Status = E_ACCESS_DENIED;
        goto Cleanup;
    }

    *Instance = FoundInstance;

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceGetInformation
(
    IN CONST SYSTEM_DRIVER_INSTANCE *Instance,
    OUT OPTIONAL DRIVER_CONTEXT *Context,
    OUT OPTIONAL SYSTEM_HEAP **Heap,
    OUT OPTIONAL SYSTEM_DRIVER_VERB *ActiveVerb,
    OUT OPTIONAL CONST CHAR16 **Name
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"GetInformation: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"GetInformation", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR != Context)
    {
        MemoryCopy(Context, &Instance->Context, sizeof(*Context));
    }

    if (NULL_PTR != Heap)
    {
        *Heap = Instance->Heap;
    }

    if (NULL_PTR != ActiveVerb)
    {
        *ActiveVerb = Instance->ActiveVerb;
    }

    if (NULL_PTR != Name)
    {
        *Name = Instance->Descriptor.Header.Name;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceCreateDmaArena
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT DRIVER_DMA_VIEW *Arena,
    IN UINT64 ByteCount,
    IN UINT64 Flags
)
{
    STATUS Status = E_OK;
    UINT64 RegionFlags = SYSTEM_DMA_REGION_FLAG_BELOW_4GIB;
    UINT64 ReservedByteCount = 0;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"CreateDmaArena: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"CreateDmaArena", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Arena)
    {
        LOG_ERROR(u"CreateDmaArena: arena output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != Arena->VirtualAddress) || (0 != Arena->DeviceAddress))
    {
        LOG_ERROR(u"CreateDmaArena: arena output has an address on entry: %x, %x", Arena->VirtualAddress, Arena->DeviceAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"CreateDmaArena: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (Flags & ~DRIVER_DMA_ARENA_64_BIT))
    {
        LOG_ERROR(u"CreateDmaArena: unknown flags %x", Flags);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SystemDriverVerbPrepare != Instance->ActiveVerb)
    {
        LOG_ERROR(u"CreateDmaArena: refused for instance %x inside verb %u, only Prepare may ask", (UINT64)Instance, (UINT64)Instance->ActiveVerb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR != Instance->DmaArena)
    {
        LOG_ERROR(u"CreateDmaArena: instance %x already has an arena", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (0 != (Flags & DRIVER_DMA_ARENA_64_BIT))
    {
        RegionFlags = 0;
    }

    Status = SystemDmaRegionCreate(&Instance->DmaArena, ByteCount, RegionFlags);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateDmaArena: creating %u bytes for instance %x failed with status %x", ByteCount, (UINT64)Instance, Status);
        goto Cleanup;
    }

    Instance->IsDma64Bit = (0 != (Flags & DRIVER_DMA_ARENA_64_BIT));
    Status = SystemDmaRegionGetInformation
    (
        Instance->DmaArena,
        &Arena->VirtualAddress,
        &Arena->DeviceAddress,
        &Arena->ByteCount,
        &ReservedByteCount
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateDmaArena: reading the arena of instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceReserveDma
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT UINT64 *ArenaOffset,
    IN UINT64 ByteCount,
    IN UINT64 Alignment
)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS ArenaVirtualAddress = 0;
    UINT64 ArenaDeviceAddress = 0;
    UINT64 ArenaByteCount = 0;
    UINT64 ReservedByteCount = 0;
    VIRTUAL_ADDRESS VirtualAddress = 0;
    UINT64 DeviceAddress = 0;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"ReserveDma: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"ReserveDma", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == ArenaOffset)
    {
        LOG_ERROR(u"ReserveDma: offset output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((SystemDriverVerbNone == Instance->ActiveVerb) || (SystemDriverVerbHandleInterrupt == Instance->ActiveVerb))
    {
        LOG_ERROR(u"ReserveDma: refused for instance %x inside verb %u", (UINT64)Instance, (UINT64)Instance->ActiveVerb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance->DmaArena)
    {
        LOG_ERROR(u"ReserveDma: instance %x has no arena", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemDmaRegionGetInformation(Instance->DmaArena, &ArenaVirtualAddress, &ArenaDeviceAddress, &ArenaByteCount, &ReservedByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReserveDma: reading the arena of instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

    Status = SystemDmaRegionReserve(Instance->DmaArena, ByteCount, Alignment, &VirtualAddress, &DeviceAddress);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReserveDma: reserving %u bytes for instance %x failed with status %x", ByteCount, (UINT64)Instance, Status);
        goto Cleanup;
    }

    *ArenaOffset = DeviceAddress - ArenaDeviceAddress;

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceSetVolume(IN SYSTEM_DRIVER_INSTANCE *Instance, IN CONST SYSTEM_VOLUME *Volume)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"SetVolume: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"SetVolume", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Volume)
    {
        LOG_ERROR(u"SetVolume: volume is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR != Instance->Volume) || (NULL_PTR != Instance->Self))
    {
        LOG_ERROR(u"SetVolume: instance %x already has volume %x or is prepared", (UINT64)Instance, (UINT64)Instance->Volume);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Instance->Volume = Volume;

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceReadVolume(IN CONST SYSTEM_DRIVER_INSTANCE *Instance, OUT VOID *Destination, IN UINT64 Sector, IN UINT32 SectorCount)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Destination)
    {
        LOG_ERROR(u"ReadVolume: destination is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"ReadVolume: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"ReadVolume", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((SystemDriverVerbNone == Instance->ActiveVerb) || (SystemDriverVerbHandleInterrupt == Instance->ActiveVerb))
    {
        LOG_ERROR(u"ReadVolume: refused for instance %x inside verb %u", (UINT64)Instance, (UINT64)Instance->ActiveVerb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance->Volume)
    {
        LOG_ERROR(u"ReadVolume: instance %x has no volume", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemVolumeRead(Destination, Instance->Volume, Sector, SectorCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"ReadVolume: %u sectors from %u for instance %x failed with status %x", (UINT64)SectorCount, Sector, (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceCreateRequestBuffer(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;
    UINT64 RegionFlags = SYSTEM_DMA_REGION_FLAG_BELOW_4GIB;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"CreateRequestBuffer: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"CreateRequestBuffer", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 == ByteCount)
    {
        LOG_ERROR(u"CreateRequestBuffer: byte count is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Instance->RequestBuffer)
    {
        LOG_ERROR(u"CreateRequestBuffer: instance %x already has a request buffer", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (TRUE == Instance->IsDma64Bit)
    {
        RegionFlags = 0;
    }

    Status = SystemDmaRegionCreate(&Instance->RequestBuffer, ByteCount, RegionFlags);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CreateRequestBuffer: creating %u bytes for instance %x failed with status %x", ByteCount, (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceGetRequestBuffer(IN CONST SYSTEM_DRIVER_INSTANCE *Instance, OUT DRIVER_DMA_VIEW *Buffer)
{
    STATUS Status = E_OK;
    UINT64 ReservedByteCount = 0;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"GetRequestBuffer: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceCheckInstance(u"GetRequestBuffer", Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"GetRequestBuffer: buffer output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != Buffer->VirtualAddress) || (0 != Buffer->DeviceAddress))
    {
        LOG_ERROR(u"GetRequestBuffer: buffer output has an address on entry: %x, %x", Buffer->VirtualAddress, Buffer->DeviceAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Instance->RequestBuffer)
    {
        LOG_ERROR(u"GetRequestBuffer: instance %x has no request buffer", (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemDmaRegionGetInformation
    (
        Instance->RequestBuffer,
        &Buffer->VirtualAddress,
        &Buffer->DeviceAddress,
        &Buffer->ByteCount,
        &ReservedByteCount
    );
    if (E_OK != Status)
    {
        LOG_ERROR(u"GetRequestBuffer: reading the buffer of instance %x failed with status %x", (UINT64)Instance, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemDriverInstanceEnd(IN OUT SYSTEM_DRIVER_INSTANCE **Instance)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"End: instance pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Instance)
    {
        LOG_ERROR(u"End: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDriverInstanceRecordCache, *Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"End: %x is not an instance", (UINT64)*Instance);
        goto Cleanup;
    }

    if (SystemDriverVerbNone != (*Instance)->ActiveVerb)
    {
        LOG_ERROR(u"End: instance %x is inside verb %u", (UINT64)*Instance, (UINT64)(*Instance)->ActiveVerb);
        Status = E_BUSY;
        goto Cleanup;
    }

    Status = SystemDriverInstanceReclaim(*Instance);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    *Instance = NULL_PTR;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDriverInstanceCheckInstance(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_DRIVER_INSTANCE *Instance)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckInstance: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemDriverInstanceRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"%s: instance is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemDriverInstanceRecordCache, Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a live instance", FunctionName, (UINT64)Instance);
        goto Cleanup;
    }

    if (TRUE == Instance->IsEnding)
    {
        LOG_ERROR(u"%s: instance %x is ending", FunctionName, (UINT64)Instance);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDriverInstanceTakeWindow(OUT UINT64 *WindowIndex)
{
    STATUS Status = E_OK;
    BOOLEAN FoundIndex = FALSE;

    if (NULL_PTR == WindowIndex)
    {
        LOG_ERROR(u"TakeWindow: window index output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    for (UINT64 Index = 0; (Index < SYSTEM_DRIVER_INSTANCE_WINDOW_COUNT) && (FALSE == FoundIndex); Index ++)
    {
        if (0 == (SystemDriverInstanceUsedWindows & (1ULL << Index)))
        {
            SystemDriverInstanceUsedWindows |= 1ULL << Index;
            *WindowIndex = Index;
            FoundIndex = TRUE;
        }
    }

    if (FALSE == FoundIndex)
    {
        LOG_ERROR(u"TakeWindow: all %u windows are in use", SYSTEM_DRIVER_INSTANCE_WINDOW_COUNT);
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemDriverInstanceReclaim(IN SYSTEM_DRIVER_INSTANCE *Instance)
{
    STATUS Status = E_OK;
    STATUS DestroyStatus = E_OK;
    SYSTEM_DRIVER_INSTANCE **Link = NULL_PTR;

    if (NULL_PTR == Instance)
    {
        LOG_ERROR(u"Reclaim: instance is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Instance->IsEnding = TRUE;

    if (NULL_PTR != Instance->Device)
    {
        Status = SystemDeviceContextCutOff(Instance->Device);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Reclaim: device %x is not cut off, all memory of window %u is kept", (UINT64)Instance->Device, Instance->WindowIndex);
            goto Cleanup;
        }
        Instance->Device = NULL_PTR;
    }

    if (NULL_PTR != Instance->Heap)
    {
        DestroyStatus = SystemHeapDestroy(&Instance->Heap);
        if (E_OK != DestroyStatus)
        {
            LOG_ERROR(u"Reclaim: destroying the heap of window %u failed with status %x", Instance->WindowIndex, DestroyStatus);
            Status = E_NOT_OK;
        }
    }

    if (NULL_PTR != Instance->DmaArena)
    {
        DestroyStatus = SystemDmaRegionDestroy(&Instance->DmaArena);
        if (E_OK != DestroyStatus)
        {
            LOG_ERROR(u"Reclaim: destroying the DMA arena of window %u failed with status %x", Instance->WindowIndex, DestroyStatus);
            Status = E_NOT_OK;
        }
    }

    if (NULL_PTR != Instance->RequestBuffer)
    {
        DestroyStatus = SystemDmaRegionDestroy(&Instance->RequestBuffer);
        if (E_OK != DestroyStatus)
        {
            LOG_ERROR(u"Reclaim: destroying the request buffer of window %u failed with status %x", Instance->WindowIndex, DestroyStatus);
            Status = E_NOT_OK;
        }
    }

    if (NULL_PTR != Instance->HeapRegion)
    {
        DestroyStatus = SystemVirtualRangeRegionDestroy(&Instance->HeapRegion);
        if (E_OK != DestroyStatus)
        {
            LOG_ERROR(u"Reclaim: destroying the heap region of window %u failed with status %x", Instance->WindowIndex, DestroyStatus);
            Status = E_NOT_OK;
        }
    }

    if (NULL_PTR != Instance->Arena)
    {
        DestroyStatus = SystemSlabArenaDestroy(&Instance->Arena);
        if (E_OK != DestroyStatus)
        {
            LOG_ERROR(u"Reclaim: destroying the arena of window %u failed with status %x", Instance->WindowIndex, DestroyStatus);
            Status = E_NOT_OK;
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"Reclaim: window %u of instance %x stays taken", Instance->WindowIndex, (UINT64)Instance);
        goto Cleanup;
    }

    Link = &SystemDriverInstances;
    while ((NULL_PTR != *Link) && (Instance != *Link))
    {
        Link = &(*Link)->Next;
    }

    if (NULL_PTR == (*Link))
    {
        LOG_ERROR(u"Reclaim: instance %x is not on the list", (UINT64)Instance);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *Link = Instance->Next;
    SystemDriverInstanceUsedWindows &= ~(1ULL << Instance->WindowIndex);

    Status = SystemSlabFree(SystemDriverInstanceRecordCache, (VOID **)&Instance);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Reclaim: freeing the instance record failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}
