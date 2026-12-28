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

#include "mcfg_parser.h"

#include "../acpi2_parser.h"
#include "../sdth_parser/sdth_parser.h"
#include "status.h"
#include "system_log.h"

#define MODULE_TAG u"MCFG"

typedef struct _MEMORY_MAPPED_CONFIGURATION_ENTRY
{
    UINT64 BaseAddress;
    UINT16 PciSegmentGroupNumber;
    UINT8 StartPciNumber;
    UINT8 EndPciNumber;
    UINT32 Reserved;
} PACKED MEMORY_MAPPED_CONFIGURATION_ENTRY;

typedef struct _MEMORY_MAPPED_CONFIGURATION
{
    SYSTEM_DESCRIPTION_TABLE_HEADER Header;
    UINT64 Reserved;
    MEMORY_MAPPED_CONFIGURATION_ENTRY Entries[];
} PACKED MEMORY_MAPPED_CONFIGURATION;

static CONST MEMORY_MAPPED_CONFIGURATION *McfgTable = NULL_PTR;

STATUS API McfgFillSystemConfigurationTable(IN CONST UINT64 MemoryMappedConfiguration,
                                            OUT SYSTEM_CONFIGURATION_TABLE *SystemConfigurationTable)
{

    MEMORY_MAPPED_CONFIGURATION *Mcfg = (MEMORY_MAPPED_CONFIGURATION *)PhysicalToVirtual(MemoryMappedConfiguration);

    SdthFillSystemConfigurationTable((UINT64)&Mcfg->Header, SystemConfigurationTable);

    McfgTable = Mcfg;

    UINT64 EntryIndex = 0;
    for (UINT64 i = sizeof(*Mcfg); i < Mcfg->Header.Length; i += sizeof(*Mcfg->Entries))
    {
        LOG_INFO(u"Base Address: 0x%x", Mcfg->Entries[EntryIndex].BaseAddress);
        LOG_INFO(u"Pci Segment Group Number: 0x%x", Mcfg->Entries[EntryIndex].PciSegmentGroupNumber);
        LOG_INFO(u"Start Pci Number: 0x%x", Mcfg->Entries[EntryIndex].StartPciNumber);
        LOG_INFO(u"End Pci Number: 0x%x", Mcfg->Entries[EntryIndex].EndPciNumber);

        SystemConfigurationTable->MemoryMappedConfigurationBaseAddress = Mcfg->Entries[EntryIndex].BaseAddress;
        ++EntryIndex;
    }

    return E_OK;
}

STATUS API Acpi2GetMcfgEntry
(
    OUT PHYSICAL_ADDRESS *BaseAddress,
    OUT UINT16 *SegmentGroup,
    OUT UINT8 *FirstBus,
    OUT UINT8 *LastBus,
    IN UINT64 Index
)
{
    STATUS Status = E_OK;
    UINT64 EntryCount = 0;

    if ((NULL_PTR == BaseAddress) || (NULL_PTR == SegmentGroup) || (NULL_PTR == FirstBus) || (NULL_PTR == LastBus))
    {
        LOG_ERROR(u"GetMcfgEntry: an output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 != *BaseAddress) || (0 != *SegmentGroup) || (0 != *FirstBus) || (0 != *LastBus))
    {
        LOG_ERROR(u"GetMcfgEntry: an output is not 0 on entry: %x, %u, %u, %u", *BaseAddress, (UINT64)*SegmentGroup, (UINT64)*FirstBus, (UINT64)*LastBus);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == McfgTable)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    EntryCount = 0;
    if (McfgTable->Header.Length > sizeof(*McfgTable))
    {
        EntryCount = (McfgTable->Header.Length - sizeof(*McfgTable)) / sizeof(McfgTable->Entries[0]);
    }

    if (Index >= EntryCount)
    {
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *BaseAddress = McfgTable->Entries[Index].BaseAddress;
    *SegmentGroup = McfgTable->Entries[Index].PciSegmentGroupNumber;
    *FirstBus = McfgTable->Entries[Index].StartPciNumber;
    *LastBus = McfgTable->Entries[Index].EndPciNumber;

Cleanup:
    return Status;
}
