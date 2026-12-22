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

#ifndef _SYSTEM_MEMORY_BOOTSTRAP_SETUP_H_
#define _SYSTEM_MEMORY_BOOTSTRAP_SETUP_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "system_memory_types.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemMemoryBootstrapSetupHigherHalfKernel(IN OUT SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

#endif /* _SYSTEM_MEMORY_BOOTSTRAP_SETUP_H_ */
