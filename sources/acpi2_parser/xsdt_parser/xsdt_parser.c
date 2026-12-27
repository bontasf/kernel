/*
 * Copyright (C) 2024, 2026 Sebastiano-Florin Bonta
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

#include "xsdt_parser.h"

#include "system_log.h"
#include "../sdth_parser/sdth_parser.h"
#include "../madt_parser/madt_parser.h"
#include "../mcfg_parser/mcfg_parser.h"
#include "../hpet_parser/hpet_parser.h"
#include "utils.h"

#define MODULE_TAG u"XSDT"

#define MADT_SIGNATURE "APIC"
#define MCFG_SIGNATURE "MCFG"
#define HPET_SIGNATURE "HPET"

typedef struct _EXTENDED_SYSTEM_DESCRIPTION_TABLE
{
    SYSTEM_DESCRIPTION_TABLE_HEADER Header;
    UINT64 Entries[];
} PACKED EXTENDED_SYSTEM_DESCRIPTION_TABLE;

STATUS API XsdtFillSystemConfigurationTable(CONST UINT64 ExtendedSystemDescriptionTable, OUT SYSTEM_CONFIGURATION_TABLE *SystemConfiguration)
{
    CHAR16 Signature[5];
    SYSTEM_DESCRIPTION_TABLE_HEADER *Sdth = NULL_PTR;
    EXTENDED_SYSTEM_DESCRIPTION_TABLE *Xsdt = (EXTENDED_SYSTEM_DESCRIPTION_TABLE *)PhysicalToVirtual(ExtendedSystemDescriptionTable);
    SdthFillSystemConfigurationTable((UINT64)&Xsdt->Header, SystemConfiguration);

    UINT64 EntryIndex = 0;
    for (UINT64 i = sizeof(*Xsdt); i < Xsdt->Header.Length; i += sizeof(*Xsdt->Entries))
    {
        Sdth = (SYSTEM_DESCRIPTION_TABLE_HEADER *)PhysicalToVirtual(Xsdt->Entries[EntryIndex]);
        Char8ToChar16(Sdth->Signature, Signature, 4);

        if (0 == MemoryCompare(Sdth->Signature, MADT_SIGNATURE, 4))
        {
            MadtFillSystemConfigurationTable(Xsdt->Entries[EntryIndex], SystemConfiguration);
        }
        else if (0 == MemoryCompare(Sdth->Signature, MCFG_SIGNATURE, 4))
        {
            McfgFillSystemConfigurationTable(Xsdt->Entries[EntryIndex], SystemConfiguration);
        }
        else if (0 == MemoryCompare(Sdth->Signature, HPET_SIGNATURE, 4))
        {
            (VOID) HpetFillSystemConfigurationTable(Xsdt->Entries[EntryIndex], SystemConfiguration);
        }
        else
        {
            LOG_DEBUG(u"Unkown Signature: %s", Signature);
        }

        ++EntryIndex;
    }

    return E_OK;
}
