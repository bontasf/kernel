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

#include "system_memory_bootstrap_relocator.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR"

#define SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_TYPE_RELATIVE    8ULL

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION
{
    UINT64 Offset;
    UINT64 Information;
    INT64 Addend;
} SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION;

/***************************************************************************************************
 *  EXTERNAL VARIABLES
 **************************************************************************************************/

extern CONST UINT8 KernelImageStart[];
extern CONST UINT8 KernelImageRelocationsStart[];
extern CONST UINT8 KernelImageRelocationsEnd[];
extern CONST UINT8 KernelImageRelocatedReadOnlyDataStart[];
extern CONST UINT8 KernelImageDataEnd[];

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemMemoryBootstrapRelocatorApply(IN VIRTUAL_ADDRESS KernelBaseAddress)
{
    STATUS Status = E_OK;
    UINT64 ImageAddress = (UINT64)KernelImageStart;
    UINT64 WritableStart = (UINT64)KernelImageRelocatedReadOnlyDataStart - ImageAddress;
    UINT64 WritableEnd = (UINT64)KernelImageDataEnd - ImageAddress;
    UINT64 TableSize = (UINT64)KernelImageRelocationsEnd - (UINT64)KernelImageRelocationsStart;
    UINT64 NumberOfEntries = TableSize / sizeof(SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION);
    SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION *RelocationTable = (SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION *)KernelImageRelocationsStart;

    if (0 != (TableSize % (sizeof(SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION))))
    {
        LOG_ERROR(u"Relocation table size %u is not a multiple of the entry size", TableSize);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 RelocationIndex = 0; RelocationIndex < NumberOfEntries; RelocationIndex ++)
    {
        if (SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_TYPE_RELATIVE != (RelocationTable[RelocationIndex].Information & 0xFFFFFFFF))
        {
            LOG_ERROR(u"Relocation %u has unsupported type %u", RelocationIndex, RelocationTable[RelocationIndex].Information & 0xFFFFFFFF);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        if (0 != (RelocationTable[RelocationIndex].Information >> 32))
        {
            LOG_ERROR(u"Relocation %u refers to symbol %u", RelocationIndex, RelocationTable[RelocationIndex].Information >> 32);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        if ((RelocationTable[RelocationIndex].Offset < WritableStart) ||
            (RelocationTable[RelocationIndex].Offset + sizeof(UINT64) > WritableEnd))
        {
            LOG_ERROR(u"Relocation %u writes outside the writable sections, offset: %x", RelocationIndex, RelocationTable[RelocationIndex].Offset);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        *(UINT64 *)(ImageAddress + RelocationTable[RelocationIndex].Offset) = KernelBaseAddress + RelocationTable[RelocationIndex].Addend;
    }

Cleanup:
    return Status;
}
