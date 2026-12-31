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

#ifndef _SYSTEM_DRIVER_SLOT_H_
#define _SYSTEM_DRIVER_SLOT_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_header.h"
#include "system_device_context.h"
#include "system_driver_instance.h"
#include "system_volume.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverSlotInit(VOID);

/* Without a device for a component that has none, like a file system */
STATUS API SystemDriverSlotCreate(OUT UINT16 *SlotIndex, IN DRIVER_INTERFACE_TYPE InterfaceType, IN OPTIONAL SYSTEM_DEVICE_CONTEXT *Device);

/* Before Commit, for a file system. A volume belongs to one slot */
STATUS API SystemDriverSlotSetVolume(IN UINT16 SlotIndex, IN CONST SYSTEM_VOLUME *Volume);

STATUS API SystemDriverSlotCommit(IN UINT16 SlotIndex, IN CONST DRIVER_HEADER *Driver);

STATUS API SystemDriverSlotAcquire(OUT SYSTEM_DRIVER_INSTANCE **Instance, IN UINT16 SlotIndex, IN DRIVER_INTERFACE_TYPE InterfaceType);

STATUS API SystemDriverSlotRelease(IN UINT16 SlotIndex, IN OUT SYSTEM_DRIVER_INSTANCE **Instance);

STATUS API SystemDriverSlotEnd(IN UINT16 SlotIndex);

#endif /* _SYSTEM_DRIVER_SLOT_H_ */
