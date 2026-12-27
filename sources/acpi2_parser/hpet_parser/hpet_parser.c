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

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "hpet_parser.h"

#include "../sdth_parser/sdth_parser.h"
#include "utils.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"HPET"

#define ACPI_ADDRESS_SPACE_SYSTEM_MEMORY    (0)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _HPET_DESCRIPTION_TABLE
{
    SYSTEM_DESCRIPTION_TABLE_HEADER Header;
    UINT32 EventTimerBlockId;
    UINT8 AddressSpaceId;
    UINT8 RegisterBitWidth;
    UINT8 RegisterBitOffset;
    UINT8 Reserved;
    UINT64 BaseAddress;
    UINT8 HpetNumber;
    UINT16 MinimumClockTick;
    UINT8 PageProtection;
} PACKED HPET_DESCRIPTION_TABLE;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API HpetFillSystemConfigurationTable(IN PHYSICAL_ADDRESS HpetTableAddress, OUT SYSTEM_CONFIGURATION_TABLE *SystemConfigurationTable)
{
    STATUS Status = E_OK;
    HPET_DESCRIPTION_TABLE *HpetDescriptionTable = NULL_PTR;

    if ((0 == HpetTableAddress) || (NULL_PTR == SystemConfigurationTable))
    {
        LOG_ERROR(u"Fill: table address is 0 or configuration output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    HpetDescriptionTable = (HPET_DESCRIPTION_TABLE *)PhysicalToVirtual(HpetTableAddress);
    (VOID) SdthFillSystemConfigurationTable(PhysicalToVirtual(HpetTableAddress), SystemConfigurationTable);

    if (HpetDescriptionTable->Header.Length < sizeof(*HpetDescriptionTable))
    {
        LOG_ERROR(u"Fill: a table of %u bytes is less than %u", (UINT64)HpetDescriptionTable->Header.Length, (UINT64)sizeof(*HpetDescriptionTable));
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (ACPI_ADDRESS_SPACE_SYSTEM_MEMORY != HpetDescriptionTable->AddressSpaceId)
    {
        LOG_ERROR(u"Fill: the registers are in address space %u, not in memory", (UINT64)HpetDescriptionTable->AddressSpaceId);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    LOG_INFO(u"Base Address: %x", HpetDescriptionTable->BaseAddress);
    SystemConfigurationTable->HpetBaseAddress = HpetDescriptionTable->BaseAddress;

Cleanup:
    return Status;
}
