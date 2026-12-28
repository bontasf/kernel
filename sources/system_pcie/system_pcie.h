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

#ifndef _SYSTEM_PCIE_H_
#define _SYSTEM_PCIE_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "system_memory_types.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPcieInit(VOID);

STATUS API SystemPcieSegmentAdd(IN PHYSICAL_ADDRESS BaseAddress, IN UINT16 SegmentGroup, IN UINT8 FirstBus, IN UINT8 LastBus);

STATUS API SystemPcieGetFunctionAddress(OUT VIRTUAL_ADDRESS *Address, IN UINT16 SegmentGroup, IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function);

#endif /* _SYSTEM_PCIE_H_ */
