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

#include "port.h"

#define PORT_UNUSED 0x0080

static STATUS API WaitOneCycle(VOID);

STATUS API PortWriteByte(IN UINT16 Port, IN UINT8 Value)
{
    ASM("outb %0, %w1" : : "a"(Value), "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

STATUS API PortWriteWord(IN CONST UINT16 Port, IN CONST UINT16 Value)
{
    ASM("outw %0, %w1" : : "a"(Value), "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

STATUS API PortWriteDoubleWord(IN CONST UINT16 Port, IN CONST UINT32 Value)
{
    ASM("outl %0, %w1" : : "a"(Value), "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

STATUS API PortReadByte(IN CONST UINT16 Port, OUT UINT8 *Value)
{
    ASM("inb %w1, %0" : "=a"(*Value) : "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

STATUS API PortReadWord(IN CONST UINT16 Port, OUT UINT16 *Value)
{
    ASM("inw %w1, %0" : "=a"(*Value) : "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

STATUS API PortReadDoubleWord(IN CONST UINT16 Port, OUT UINT32 *Value)
{
    ASM("inl %w1, %0" : "=a"(*Value) : "Nd"(Port) : "memory");
    WaitOneCycle();
    return E_OK;
}

static STATUS API WaitOneCycle(VOID)
{
    ASM("outb %%al, $0x80" : : "a"(0));
    return E_OK;
}
