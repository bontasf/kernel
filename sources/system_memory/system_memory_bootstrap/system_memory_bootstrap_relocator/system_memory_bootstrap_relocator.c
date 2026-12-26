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
#include "system_memory_types.h"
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
    UINT64 TableSize = 0;
    UINT64 NumberOfEntries = 0;
    SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION *RelocationTable = (SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION *)KernelImageRelocationsStart;

    if (0 != (KernelBaseAddress % SYSTEM_MEMORY_PAGE_SIZE))
    {
        LOG_ERROR(u"Apply: kernel base address %x is not page aligned", KernelBaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SYSTEM_MEMORY_HIGHER_HALF_START > KernelBaseAddress)
    {
        LOG_ERROR(u"Apply: kernel base address %x is not in the higher half", KernelBaseAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((UINT64)KernelImageRelocationsEnd < (UINT64)KernelImageRelocationsStart)
    {
        LOG_ERROR(u"Apply: relocation table ends at %x before it starts at %x", (UINT64)KernelImageRelocationsEnd, (UINT64)KernelImageRelocationsStart);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if ((WritableEnd < WritableStart) || ((WritableEnd - WritableStart) < sizeof(UINT64)))
    {
        LOG_ERROR(u"Apply: writable sections %x to %x are empty or inverted", WritableStart, WritableEnd);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    TableSize = (UINT64)KernelImageRelocationsEnd - (UINT64)KernelImageRelocationsStart;
    NumberOfEntries = TableSize / sizeof(SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION);

    if (0 != (TableSize % sizeof(SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_RELOCATION)))
    {
        LOG_ERROR(u"Apply: relocation table size %u is not a multiple of the entry size", TableSize);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 RelocationIndex = 0; RelocationIndex < NumberOfEntries; RelocationIndex ++)
    {
        if (SYSTEM_MEMORY_BOOTSTRAP_RELOCATOR_TYPE_RELATIVE != (RelocationTable[RelocationIndex].Information & 0xFFFFFFFF))
        {
            LOG_ERROR(u"Apply: relocation %u has unsupported type %u", RelocationIndex, RelocationTable[RelocationIndex].Information & 0xFFFFFFFF);
            Status = E_NOT_SUPPORTED;
            goto Cleanup;
        }

        if (0 != (RelocationTable[RelocationIndex].Information >> 32))
        {
            LOG_ERROR(u"Apply: relocation %u refers to symbol %u", RelocationIndex, RelocationTable[RelocationIndex].Information >> 32);
            Status = E_NOT_SUPPORTED;
            goto Cleanup;
        }

        if ((RelocationTable[RelocationIndex].Offset < WritableStart) ||
            (RelocationTable[RelocationIndex].Offset > (WritableEnd - sizeof(UINT64))))
        {
            LOG_ERROR(u"Apply: relocation %u writes outside the writable sections, offset: %x", RelocationIndex, RelocationTable[RelocationIndex].Offset);
            Status = E_NOT_OK;
            goto Cleanup;
        }

        *(UINT64 *)(ImageAddress + RelocationTable[RelocationIndex].Offset) = KernelBaseAddress + RelocationTable[RelocationIndex].Addend;
    }

Cleanup:
    return Status;
}
