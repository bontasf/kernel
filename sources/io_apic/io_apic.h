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

#ifndef _IO_APIC_H_
#define _IO_APIC_H_

#include "platform_types.h"

STATUS API IoApicInit(IN CONST UINT64 BaseAddress);

STATUS API IoApicWriteRegister(IN CONST UINT8 Register, IN CONST UINT32 Value);

STATUS API IoApicReadRegister(IN CONST UINT8 Register, OUT UINT32 *Value);

STATUS API IoApicRedirectInterrupt(IN CONST UINT8 Source, IN CONST UINT8 InterruptVector);

#endif /* _IO_APIC_ */
