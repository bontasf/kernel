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

#ifndef _SYSTEM_VIRTUAL_RANGE_H_
#define _SYSTEM_VIRTUAL_RANGE_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_VIRTUAL_RANGE_REGION SYSTEM_VIRTUAL_RANGE_REGION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualRangeInit(VOID);

STATUS API SystemVirtualRangeRegionCreate
(
    OUT SYSTEM_VIRTUAL_RANGE_REGION **Region,
    IN VIRTUAL_ADDRESS BaseAddress,
    IN UINT64 PageCount
);

STATUS API SystemVirtualRangeRegionDestroy(IN OUT SYSTEM_VIRTUAL_RANGE_REGION **Region);

STATUS API SystemVirtualRangeAllocate
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    OUT VIRTUAL_ADDRESS *Address,
    IN UINT64 PageCount
);

STATUS API SystemVirtualRangeFree(IN SYSTEM_VIRTUAL_RANGE_REGION *Region, IN OUT VIRTUAL_ADDRESS *Address);

STATUS API SystemVirtualRangeGetPageCount
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT UINT64 *PageCount
);

STATUS API SystemVirtualRangeFindContaining
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS Address,
    OUT VIRTUAL_ADDRESS *RangeAddress,
    OUT UINT64 *PageCount
);

STATUS API SystemVirtualRangeFindNextLive
(
    IN SYSTEM_VIRTUAL_RANGE_REGION *Region,
    IN VIRTUAL_ADDRESS PreviousAddress,
    OUT VIRTUAL_ADDRESS *Address,
    OUT UINT64 *PageCount
);

#endif /* _SYSTEM_VIRTUAL_RANGE_H_ */
