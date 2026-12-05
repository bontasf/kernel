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

#ifndef _INTERRUPT_DESCRIPTOR_TABLE_H_
#define _INTERRUPT_DESCRIPTOR_TABLE_H_

#include "platform_types.h"

#define TYPE_ATTRIBUTES_TRAP 0x8F
#define TYPE_ATTRIBUTES_INTERRUPT 0x8E
#define TYPE_ATTRIBUTES_SYSCALL 0xEE

STATUS API InterruptDescriptorTableInit(VOID);

STATUS API InterruptDescriptorTableSetISR(IN CONST UINT8 IsrNumber, IN CONST UINT64 IsrAddress, IN CONST UINT8 TypeAttributes);

#endif /* _INTERRUPT_DESCRIPTOR_TABLE_H_ */
