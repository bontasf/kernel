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

#ifndef _SYSTEM_STORAGE_MANAGER_H_
#define _SYSTEM_STORAGE_MANAGER_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "mass_storage/block_device.h"
#include "system_block.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemStorageManagerInit(VOID);

/* A controller that fails does not stop the others; the first failure is returned */
STATUS API SystemStorageManagerStart(VOID);

/* Counts the disks of the whole machine; E_NOT_FOUND after the last one */
STATUS API SystemStorageManagerGetUnit(OUT RESOURCE_ID *Device, OUT BLOCK_UNIT_INFORMATION *Information, IN UINT64 Index);

#endif /* _SYSTEM_STORAGE_MANAGER_H_ */
