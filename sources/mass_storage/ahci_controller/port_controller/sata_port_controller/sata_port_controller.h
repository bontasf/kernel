/*
 * Copyright (C) 2024 Sebastiano-Florin Bonta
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

#ifndef _SATA_PORT_CONTROLLER_H_
#define _SATA_PORT_CONTROLLER_H_

#include "platform_types.h"
#include "port_control.h"

typedef struct _SATA_PORT_CONTROLLER SATA_PORT_CONTROLLER;

typedef struct _SATA_PORT_CONTROLLER_INTERNAL SATA_PORT_CONTROLLER_INTERNAL;

typedef STATUS(API *SATA_PORT_CONTROLLER_GET_DEVICE_NAME)(
    IN SATA_PORT_CONTROLLER *SataController,
    OUT CHAR16 *DeviceName);

typedef STATUS(API *SATA_PORT_CONTROLLER_READ_SECTORS)(
    IN SATA_PORT_CONTROLLER *SataController,
    IN CONST UINT64 SectorOffset,
    IN CONST UINT64 NumberOfSectors,
    OUT VOID *Buffer);

typedef STATUS(API *SATA_PORT_CONTROLLER_WRITE_SECTORS)(
    IN SATA_PORT_CONTROLLER *SataController,
    IN CONST UINT64 SectorOffset,
    IN CONST UINT64 NumberOfSectors,
    IN CONST VOID *Buffer);

typedef struct _SATA_PORT_CONTROLLER
{
    SATA_PORT_CONTROLLER_INTERNAL *Internal;
    SATA_PORT_CONTROLLER_GET_DEVICE_NAME GetDeviceName;
    SATA_PORT_CONTROLLER_READ_SECTORS ReadSectors;
    SATA_PORT_CONTROLLER_WRITE_SECTORS WriteSectors;
} SATA_PORT_CONTROLLER;

STATUS API SataPortControllerInit(PORT_CONTROL *PortControl, IN CONST CHAR16 *DeviceName, OUT SATA_PORT_CONTROLLER **SataPortController);

#endif /* _SATA_PORT_CONTROLLER_H_ */
