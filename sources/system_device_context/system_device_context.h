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

#ifndef _SYSTEM_DEVICE_CONTEXT_H_
#define _SYSTEM_DEVICE_CONTEXT_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_services.h"
#include "system_pcie.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DEVICE_CONTEXT SYSTEM_DEVICE_CONTEXT;

typedef struct _SYSTEM_DEVICE_CONTEXT_INFORMATION
{
    /* 0 when the register does not exist or is not memory */
    VIRTUAL_ADDRESS BaseAddressRegisters[DRIVER_BASE_ADDRESS_REGISTER_COUNT];
    UINT64 BaseAddressRegisterByteCounts[DRIVER_BASE_ADDRESS_REGISTER_COUNT];

    DRIVER_DMA_VIEW Shared;
} SYSTEM_DEVICE_CONTEXT_INFORMATION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDeviceContextInit(VOID);

/* The device comes out with memory decoding on and bus mastering off */
STATUS API SystemDeviceContextCreate(OUT SYSTEM_DEVICE_CONTEXT **Device, IN SYSTEM_PCIE_FUNCTION *Function, IN UINT64 SharedRegionByteCount);

STATUS API SystemDeviceContextGetInformation(IN CONST SYSTEM_DEVICE_CONTEXT *Device, OUT SYSTEM_DEVICE_CONTEXT_INFORMATION *Information);

STATUS API SystemDeviceContextEnableDma(IN SYSTEM_DEVICE_CONTEXT *Device);

STATUS API SystemDeviceContextCutOff(IN SYSTEM_DEVICE_CONTEXT *Device);

STATUS API SystemDeviceContextDestroy(IN OUT SYSTEM_DEVICE_CONTEXT **Device);

#endif /* _SYSTEM_DEVICE_CONTEXT_H_ */
