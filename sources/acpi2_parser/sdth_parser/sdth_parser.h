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

#ifndef _STDH_PARSER_H_
#define _STDH_PARSER_H_

#include "platform_types.h"
#include "system_configuration_table.h"

typedef struct _SYSTEM_DESCRIPTION_TABLE_HEADER
{
    CHAR8 Signature[4];
    UINT32 Length;
    UINT8 Revision;
    UINT8 Checksum;
    CHAR8 OemId[6];
    CHAR8 OemTabelId[8];
    UINT32 OemRevision;
    UINT32 CreatorId;
    UINT32 CreatorRevision;
} PACKED SYSTEM_DESCRIPTION_TABLE_HEADER;

STATUS API SdthFillSystemConfigurationTable(CONST UINT64 SystemDescriptionTableHeader, OUT SYSTEM_CONFIGURATION_TABLE* SystemConfiguration);

#endif /* _STDH_PARSER_H_ */
