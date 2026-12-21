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

#include "msr.h"

STATUS API MsrWrite(IN CONST UINT32 MsrId, IN CONST UINT64 Value)
{
    ASM("wrmsr" : : "c"(MsrId), "a"((UINT32)Value), "d"((UINT32)(Value >> 32ULL)) : "memory");
    return E_OK;
}

STATUS API MsrRead(IN CONST UINT32 MsrId, OUT UINT64 *Value)
{
    UINT32 Low = 0;
    UINT32 High = 0;
    ASM("rdmsr" : "=a"(Low), "=d"(High) : "c"(MsrId));
    *Value = ((UINT64)High << 32ULL) | Low;
    return E_OK;
}
