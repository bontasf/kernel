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

#ifndef _MSR_H_
#define _MSR_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MSR_PAGE_ATTRIBUTE_TABLE                    0x277
#define MSR_EXTENDED_FEATURE_ENABLE_REGISTER        0xC0000080

#define MSR_EXTENDED_FEATURE_ENABLE_NO_EXECUTE      (1ULL << 11)

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API MsrWrite(IN CONST UINT32 MsrId, IN CONST UINT64 Value);

STATUS API MsrRead(IN CONST UINT32 MsrId, OUT UINT64* Value);

#endif /* _MSR_H_ */
