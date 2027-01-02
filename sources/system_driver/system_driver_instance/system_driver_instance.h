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

#ifndef _SYSTEM_DRIVER_INSTANCE_H_
#define _SYSTEM_DRIVER_INSTANCE_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_header.h"
#include "system_device_context.h"
#include "system_heap.h"
#include "system_volume.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DRIVER_INSTANCE SYSTEM_DRIVER_INSTANCE;

typedef enum _SYSTEM_DRIVER_VERB
{
    SystemDriverVerbNone = 0,
    SystemDriverVerbPrepare,
    SystemDriverVerbAttachDevice,
    SystemDriverVerbDetachDevice,
    SystemDriverVerbHandleInterrupt,
    SystemDriverVerbBlockSubmitIdentify,
    SystemDriverVerbBlockGetUnit,
    SystemDriverVerbBlockSubmitRead,
    SystemDriverVerbBlockSubmitWrite,
    SystemDriverVerbBlockSubmitFlush,
    SystemDriverVerbPartitionFindEntries,
    SystemDriverVerbPartitionCheckEntries,
    SystemDriverVerbPartitionGetPartition,
    SystemDriverVerbFileSystemOpen,
    SystemDriverVerbFileSystemClose,
    SystemDriverVerbFileSystemRead,
    SystemDriverVerbCount
} SYSTEM_DRIVER_VERB;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverInstanceInit(VOID);

STATUS API SystemDriverInstanceCreate(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN CONST DRIVER_HEADER *Driver);

STATUS API SystemDriverInstancePrepare(IN SYSTEM_DRIVER_INSTANCE *Instance, IN CONST DRIVER_CONFIGURATION *Configuration);

/* From here on the instance owns the device; it is cut off first */
STATUS API SystemDriverInstanceAttachDevice(IN SYSTEM_DRIVER_INSTANCE *Instance, IN SYSTEM_DEVICE_CONTEXT *Device);

/* Only inside AttachDevice */
STATUS API SystemDriverInstanceEnableDma(IN SYSTEM_DRIVER_INSTANCE *Instance);

STATUS API SystemDriverInstanceEnter
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    IN SYSTEM_DRIVER_VERB Verb,
    OUT VOID **Self,
    OUT CONST DRIVER_HEADER **Driver
);

STATUS API SystemDriverInstanceLeave(IN SYSTEM_DRIVER_INSTANCE *Instance);

STATUS API SystemDriverInstanceFromContext(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN CONST DRIVER_CONTEXT *Context);

STATUS API SystemDriverInstanceGetInformation
(
    IN CONST SYSTEM_DRIVER_INSTANCE *Instance,
    OUT OPTIONAL DRIVER_CONTEXT *Context,
    OUT OPTIONAL SYSTEM_HEAP **Heap,
    OUT OPTIONAL SYSTEM_DRIVER_VERB *ActiveVerb,
    OUT OPTIONAL CONST CHAR16 **Name
);

STATUS API SystemDriverInstanceCreateDmaArena
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT DRIVER_DMA_VIEW *Arena,
    IN UINT64 ByteCount,
    IN UINT64 Flags
);

STATUS API SystemDriverInstanceReserveDma
(
    IN SYSTEM_DRIVER_INSTANCE *Instance,
    OUT UINT64 *ArenaOffset,
    IN UINT64 ByteCount,
    IN UINT64 Alignment
);

/* Before Prepare, for a file system. The volume is borrowed */
STATUS API SystemDriverInstanceSetVolume(IN SYSTEM_DRIVER_INSTANCE *Instance, IN CONST SYSTEM_VOLUME *Volume);

/* Only sectors of the instance's own volume */
STATUS API SystemDriverInstanceReadVolume(IN CONST SYSTEM_DRIVER_INSTANCE *Instance, OUT VOID *Destination, IN UINT64 Sector, IN UINT32 SectorCount);

STATUS API SystemDriverInstanceCreateRequestBuffer(IN SYSTEM_DRIVER_INSTANCE *Instance, IN UINT64 ByteCount);

STATUS API SystemDriverInstanceGetRequestBuffer(IN CONST SYSTEM_DRIVER_INSTANCE *Instance, OUT DRIVER_DMA_VIEW *Buffer);

STATUS API SystemDriverInstanceEnd(IN OUT SYSTEM_DRIVER_INSTANCE **Instance);

#endif /* _SYSTEM_DRIVER_INSTANCE_H_ */
