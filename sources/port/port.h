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

#ifndef _PORT_H_
#define _PORT_H_

#include "platform_types.h"

STATUS API NO_CALLER_SAVED_REGISTERS PortWriteByte(IN UINT16 Port, IN UINT8 Value);

STATUS API NO_CALLER_SAVED_REGISTERS PortWriteWord(IN CONST UINT16 Port, IN CONST UINT16 Value);

STATUS API NO_CALLER_SAVED_REGISTERS PortWriteDoubleWord(IN CONST UINT16 Port, IN CONST UINT32 Value);

STATUS API NO_CALLER_SAVED_REGISTERS PortReadByte(IN CONST UINT16 Port, OUT UINT8 *Value);

STATUS API NO_CALLER_SAVED_REGISTERS PortReadWord(IN CONST UINT16 Port, OUT UINT16 *Value);

STATUS API NO_CALLER_SAVED_REGISTERS PortReadDoubleWord(IN CONST UINT16 Port, OUT UINT32* Value);

#endif /* _PORT_H_ */
