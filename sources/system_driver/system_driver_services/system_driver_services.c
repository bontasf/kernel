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

#include "system_driver_services.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_heap.h"
#include "system_time.h"
#include "system_driver_instance.h"
#include "system_completion.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_DRIVER_SERVICES"

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemDriverServicesMemoryAllocate(IN CONST DRIVER_CONTEXT *Context, OUT VOID **Buffer, IN UINT64 ByteCount);

static STATUS API SystemDriverServicesMemoryFree(IN CONST DRIVER_CONTEXT *Context, IN OUT VOID **Buffer);

static STATUS API SystemDriverServicesMemoryCopy(OUT VOID *Destination, IN CONST VOID *Source, IN UINT64 ByteCount);

static STATUS API SystemDriverServicesMemorySet(OUT VOID *Buffer, IN UINT8 Value, IN UINT64 ByteCount);

static STATUS API SystemDriverServicesMemoryCompare(OUT BOOLEAN *IsEqual, IN CONST VOID *First, IN CONST VOID *Second, IN UINT64 ByteCount);

static STATUS API SystemDriverServicesLog(IN CONST DRIVER_CONTEXT *Context, IN UINT32 Level, IN CONST CHAR16 *Format, ...);

static STATUS API SystemDriverServicesTimeGetNanoseconds(OUT UINT64 *Nanoseconds);

static STATUS API SystemDriverServicesDmaArenaRequest(IN CONST DRIVER_CONTEXT *Context, OUT DRIVER_DMA_VIEW *Arena, IN UINT64 ByteCount, IN UINT64 Flags);

static STATUS API SystemDriverServicesDmaReserve(IN CONST DRIVER_CONTEXT *Context, OUT UINT64 *ArenaOffset, IN UINT64 ByteCount, IN UINT64 Alignment);

static STATUS API SystemDriverServicesDeviceEnableDma(IN CONST DRIVER_CONTEXT *Context);

static STATUS API SystemDriverServicesVolumeRead(IN CONST DRIVER_CONTEXT *Context, OUT VOID *Destination, IN UINT64 Sector, IN UINT32 SectorCount);

static STATUS API SystemDriverServicesGetHeap(IN CONST CHAR16 *ServiceName, IN CONST DRIVER_CONTEXT *Context, OUT SYSTEM_HEAP **Heap);

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static CONST DRIVER_SERVICES_COMMON SystemDriverServicesCommon =
{
    .StructSize = sizeof(DRIVER_SERVICES_COMMON),
    .MemoryAllocate = SystemDriverServicesMemoryAllocate,
    .MemoryFree = SystemDriverServicesMemoryFree,
    .MemoryCopy = SystemDriverServicesMemoryCopy,
    .MemorySet = SystemDriverServicesMemorySet,
    .MemoryCompare = SystemDriverServicesMemoryCompare,
    .Log = SystemDriverServicesLog,
    .TimeGetNanoseconds = SystemDriverServicesTimeGetNanoseconds,
};

static CONST DEVICE_SERVICES SystemDriverServicesDevice =
{
    .StructSize = sizeof(DEVICE_SERVICES),
    .DmaArenaRequest = SystemDriverServicesDmaArenaRequest,
    .DmaReserve = SystemDriverServicesDmaReserve,
    .DeviceEnableDma = SystemDriverServicesDeviceEnableDma,
    .UpcallPost = SystemCompletionPost,
};

static CONST FILE_SYSTEM_SERVICES SystemDriverServicesFileSystem =
{
    .StructSize = sizeof(FILE_SYSTEM_SERVICES),
    .VolumeRead = SystemDriverServicesVolumeRead,
};

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverServicesGetCommon(OUT CONST DRIVER_SERVICES_COMMON **Services)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Services)
    {
        LOG_ERROR(u"GetCommon: services output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Services)
    {
        LOG_ERROR(u"GetCommon: services output is not NULL on entry: %x", (UINT64)*Services);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Services = &SystemDriverServicesCommon;

Cleanup:
    return Status;
}

STATUS API SystemDriverServicesGetDevice(OUT CONST DEVICE_SERVICES **Services)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Services)
    {
        LOG_ERROR(u"GetDevice: services output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Services)
    {
        LOG_ERROR(u"GetDevice: services output is not NULL on entry: %x", (UINT64)*Services);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Services = &SystemDriverServicesDevice;

Cleanup:
    return Status;
}

STATUS API SystemDriverServicesGetFileSystem(OUT CONST FILE_SYSTEM_SERVICES **Services)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Services)
    {
        LOG_ERROR(u"GetFileSystem: services output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Services)
    {
        LOG_ERROR(u"GetFileSystem: services output is not NULL on entry: %x", (UINT64)*Services);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *Services = &SystemDriverServicesFileSystem;

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemDriverServicesMemoryAllocate(IN CONST DRIVER_CONTEXT *Context, OUT VOID **Buffer, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;
    SYSTEM_HEAP *InstanceHeap = NULL_PTR;

    if (NULL_PTR == Context)
    {
        LOG_ERROR(u"MemoryAllocate: context is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverServicesGetHeap(u"MemoryAllocate", Context, &InstanceHeap);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemHeapAllocateFrom(InstanceHeap, Buffer, ByteCount);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesMemoryFree(IN CONST DRIVER_CONTEXT *Context, IN OUT VOID **Buffer)
{
    STATUS Status = E_OK;
    SYSTEM_HEAP *InstanceHeap = NULL_PTR;

    if (NULL_PTR == Context)
    {
        LOG_ERROR(u"MemoryFree: context is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverServicesGetHeap(u"MemoryFree", Context, &InstanceHeap);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemHeapFreeTo(InstanceHeap, Buffer);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesMemoryCopy(OUT VOID *Destination, IN CONST VOID *Source, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == Destination) || (NULL_PTR == Source))
    {
        LOG_ERROR(u"MemoryCopy: destination %x or source %x is NULL", (UINT64)Destination, (UINT64)Source);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemoryCopy(Destination, Source, ByteCount);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesMemorySet(OUT VOID *Buffer, IN UINT8 Value, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Buffer)
    {
        LOG_ERROR(u"MemorySet: buffer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(Buffer, Value, ByteCount);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesMemoryCompare(OUT BOOLEAN *IsEqual, IN CONST VOID *First, IN CONST VOID *Second, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;

    if ((NULL_PTR == IsEqual) || (NULL_PTR == First) || (NULL_PTR == Second))
    {
        LOG_ERROR(u"MemoryCompare: output %x, first %x or second %x is NULL", (UINT64)IsEqual, (UINT64)First, (UINT64)Second);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *IsEqual = (0 == MemoryCompare(First, Second, ByteCount));

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesLog(IN CONST DRIVER_CONTEXT *Context, IN UINT32 Level, IN CONST CHAR16 *Format, ...)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    CONST CHAR16 *Name = NULL_PTR;
    __builtin_ms_va_list Values;

    if (NULL_PTR == Context)
    {
        LOG_ERROR(u"Log: context is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (Level > LOG_LEVEL_ERROR)
    {
        LOG_ERROR(u"Log: context %x passed level %u, the highest is %u", Context->Value, (UINT64)Level, (UINT64)LOG_LEVEL_ERROR);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Format)
    {
        LOG_ERROR(u"Log: context %x passed a NULL format", Context->Value);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceGetInformation(Instance, NULL_PTR, NULL_PTR, NULL_PTR, &Name);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    __builtin_ms_va_start(Values, Format);
    Status = LogWriteDriverLine(Level, Name, Format, Values);
    __builtin_ms_va_end(Values);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesTimeGetNanoseconds(OUT UINT64 *Nanoseconds)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Nanoseconds)
    {
        LOG_ERROR(u"TimeGetNanoseconds: output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemTimeGetNanoseconds(Nanoseconds);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesDmaArenaRequest(IN CONST DRIVER_CONTEXT *Context, OUT DRIVER_DMA_VIEW *Arena, IN UINT64 ByteCount, IN UINT64 Flags)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceCreateDmaArena(Instance, Arena, ByteCount, Flags);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesDmaReserve(IN CONST DRIVER_CONTEXT *Context, OUT UINT64 *ArenaOffset, IN UINT64 ByteCount, IN UINT64 Alignment)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceReserveDma(Instance, ArenaOffset, ByteCount, Alignment);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesDeviceEnableDma(IN CONST DRIVER_CONTEXT *Context)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnableDma(Instance);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesVolumeRead(IN CONST DRIVER_CONTEXT *Context, OUT VOID *Destination, IN UINT64 Sector, IN UINT32 SectorCount)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceReadVolume(Instance, Destination, Sector, SectorCount);

Cleanup:
    return Status;
}

static STATUS API SystemDriverServicesGetHeap(IN CONST CHAR16 *ServiceName, IN CONST DRIVER_CONTEXT *Context, OUT SYSTEM_HEAP **Heap)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Instance = NULL_PTR;
    SYSTEM_DRIVER_VERB ActiveVerb = SystemDriverVerbNone;
    SYSTEM_HEAP *InstanceHeap = NULL_PTR;

    if ((NULL_PTR == ServiceName) || (NULL_PTR == Heap))
    {
        LOG_ERROR(u"GetHeap: service name or heap output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Context)
    {
        LOG_ERROR(u"%s: context is NULL", ServiceName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceFromContext(&Instance, Context);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemDriverInstanceGetInformation(Instance, NULL_PTR, &InstanceHeap, &ActiveVerb, NULL_PTR);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if ((SystemDriverVerbNone == ActiveVerb) || (SystemDriverVerbHandleInterrupt == ActiveVerb))
    {
        LOG_ERROR(u"%s: refused for context %x inside verb %u", ServiceName, Context->Value, (UINT64)ActiveVerb);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *Heap = InstanceHeap;

Cleanup:
    return Status;
}
