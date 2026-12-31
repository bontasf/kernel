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

#ifndef _SYSTEM_DRIVER_SERVICES_H_
#define _SYSTEM_DRIVER_SERVICES_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_services.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDriverServicesGetCommon(OUT CONST DRIVER_SERVICES_COMMON **Services);

STATUS API SystemDriverServicesGetDevice(OUT CONST DEVICE_SERVICES **Services);

STATUS API SystemDriverServicesGetFileSystem(OUT CONST FILE_SYSTEM_SERVICES **Services);

#endif /* _SYSTEM_DRIVER_SERVICES_H_ */
