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
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_PCIE_FUNCTION SYSTEM_PCIE_FUNCTION;

typedef struct _SYSTEM_PCIE_FUNCTION_INFORMATION
{
    UINT16 SegmentGroup;
    UINT8 Bus;
    UINT8 Device;
    UINT8 Function;

    UINT8 ClassCode;
    UINT8 SubclassCode;
    UINT8 ProgrammingInterface;
    UINT16 VendorId;
    UINT16 DeviceId;

    /* Without the multi-function bit */
    UINT8 HeaderType;
    BOOLEAN IsMultiFunction;

    /* 0 when the function has none */
    UINT8 MsiCapabilityOffset;
} SYSTEM_PCIE_FUNCTION_INFORMATION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPcieInit(VOID);

STATUS API SystemPcieSegmentAdd(IN PHYSICAL_ADDRESS BaseAddress, IN UINT16 SegmentGroup, IN UINT8 FirstBus, IN UINT8 LastBus);

STATUS API SystemPcieGetFunctionAddress(OUT VIRTUAL_ADDRESS *Address, IN UINT16 SegmentGroup, IN UINT8 Bus, IN UINT8 Device, IN UINT8 Function);

STATUS API SystemPcieEnumerate(VOID);

/* NULL_PTR starts the walk, E_NOT_FOUND ends it */
STATUS API SystemPcieFunctionGetNext(OUT SYSTEM_PCIE_FUNCTION **Next, IN OPTIONAL CONST SYSTEM_PCIE_FUNCTION *Previous);

STATUS API SystemPcieFunctionGetInformation(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT SYSTEM_PCIE_FUNCTION_INFORMATION *Information);

STATUS API SystemPcieFunctionRead16(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT16 *Value, IN UINT32 Offset);

STATUS API SystemPcieFunctionRead32(IN CONST SYSTEM_PCIE_FUNCTION *Function, OUT UINT32 *Value, IN UINT32 Offset);

STATUS API SystemPcieFunctionWrite16(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT16 Value, IN UINT32 Offset);

STATUS API SystemPcieFunctionWrite32(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT32 Value, IN UINT32 Offset);

STATUS API SystemPcieFunctionSetCommand(IN SYSTEM_PCIE_FUNCTION *Function, IN UINT16 BitsToSet, IN UINT16 BitsToClear);

#endif /* _SYSTEM_PCIE_H_ */
