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

#ifndef _SYSTEM_BLOCK_H_
#define _SYSTEM_BLOCK_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "mass_storage/block_device.h"
#include "system_driver_instance.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

/* [Slot:16][Unit:16][Generation:32] */
typedef struct _RESOURCE_ID
{
    UINT64 Value;
} RESOURCE_ID;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemBlockInit(VOID);

STATUS API SystemBlockIdentifyUnits(IN SYSTEM_DRIVER_INSTANCE *Instance, OUT UINT32 *UnitCount, IN UINT16 SlotIndex);

STATUS API SystemBlockForgetUnits(IN UINT16 SlotIndex);

STATUS API SystemBlockFindUnit(OUT RESOURCE_ID *Device, IN UINT16 SlotIndex, IN UINT32 Index);

STATUS API SystemBlockGetUnit(OUT BLOCK_UNIT_INFORMATION *Information, IN CONST RESOURCE_ID *Device);

STATUS API SystemBlockRead(OUT VOID *Destination, IN CONST RESOURCE_ID *Device, IN UINT64 Lba, IN UINT32 SectorCount);

#endif /* _SYSTEM_BLOCK_H_ */
