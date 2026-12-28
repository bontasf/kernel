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

#ifndef _ACPI2_H_PARSER_
#define _ACPI2_H_PARSER_

#include "platform_types.h"
#include "system_configuration_table.h"

STATUS API Acpi2FillSystemConfigurationTable(IN CONST UINT64 RootSystemDescriptonPointer,
                                        OUT SYSTEM_CONFIGURATION_TABLE *SystemConfigurationTable);

/* E_NOT_FOUND past the last entry */
STATUS API Acpi2GetMcfgEntry
(
    OUT PHYSICAL_ADDRESS *BaseAddress,
    OUT UINT16 *SegmentGroup,
    OUT UINT8 *FirstBus,
    OUT UINT8 *LastBus,
    IN UINT64 Index
);

#endif /* _ACPI2_H_PARSER_ */
