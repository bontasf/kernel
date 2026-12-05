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

#ifndef _GLOBABL_DESCRIPTOR_TABLE_H_
#define _GLOBABL_DESCRIPTOR_TABLE_H_

#include "platform_types.h"

#define GLOBAL_DESCRIPTOR_TABLE_MAXIMUM_NUMBER_OF_SEGMENTS 10

typedef struct _GDT_ENTRY
{
    UINT64 Base;
    UINT32 Limit;
    UINT8 Flags;
    UINT8 AccessByte;
} GDT_ENTRY;

STATUS API GlobalDescriptorTableInit(IN CONST GDT_ENTRY* Entries, IN UINT64 NumberOfEntries);

#endif /* _GLOBABL_DESCRIPTOR_TABLE_H_ */
