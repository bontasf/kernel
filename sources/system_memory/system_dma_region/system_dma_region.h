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

#ifndef _SYSTEM_DMA_REGION_H_
#define _SYSTEM_DMA_REGION_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define SYSTEM_DMA_REGION_FLAG_BELOW_4GIB   (1ULL << 0)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_DMA_REGION SYSTEM_DMA_REGION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemDmaRegionInit(VOID);

STATUS API SystemDmaRegionCreate(OUT SYSTEM_DMA_REGION **Region, IN UINT64 ByteCount, IN UINT64 Flags);

STATUS API SystemDmaRegionReserve
(
    IN SYSTEM_DMA_REGION *Region,
    IN UINT64 ByteCount,
    IN UINT64 Alignment,
    OUT VIRTUAL_ADDRESS *VirtualAddress,
    OUT UINT64 *DeviceAddress
);

STATUS API SystemDmaRegionGetInformation
(
    IN CONST SYSTEM_DMA_REGION *Region,
    OUT VIRTUAL_ADDRESS *VirtualAddress,
    OUT UINT64 *DeviceAddress,
    OUT UINT64 *ByteCount,
    OUT UINT64 *ReservedByteCount
);

STATUS API SystemDmaRegionDestroy(IN OUT SYSTEM_DMA_REGION **Region);

#endif /* _SYSTEM_DMA_REGION_H_ */
