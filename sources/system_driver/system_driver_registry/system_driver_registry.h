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

#ifndef _SYSTEM_DRIVER_REGISTRY_H_
#define _SYSTEM_DRIVER_REGISTRY_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_header.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverRegistryCheck(IN CONST DRIVER_HEADER *Driver);

STATUS API SystemDriverRegistryFind
(
    OUT CONST DRIVER_HEADER **Driver,
    IN DRIVER_INTERFACE_TYPE InterfaceType,
    IN UINT8 ClassCode,
    IN UINT8 SubclassCode,
    IN UINT8 ProgrammingInterface
);

/* For drivers without a device; E_NOT_FOUND after the last one of the type */
STATUS API SystemDriverRegistryGetByIndex(OUT CONST DRIVER_HEADER **Driver, IN DRIVER_INTERFACE_TYPE InterfaceType, IN UINT64 Index);

#endif /* _SYSTEM_DRIVER_REGISTRY_H_ */
