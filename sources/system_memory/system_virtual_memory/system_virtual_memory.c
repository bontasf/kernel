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

#include "system_virtual_memory.h"

#include "utils.h"
#include "system_physical_memory.h"
#include "msr.h"
#include "system_log.h"
#include "system_paging.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_VIRTUAL_MEMORY"

#define SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB (126ULL)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_VIRTUAL_MEMORY_SPACE
{
    PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress;
    VIRTUAL_ADDRESS PageMapLevel4VirtualAddress;
    UINT64 Reserved0;
    UINT64 Reserved1;
} SYSTEM_VIRTUAL_MEMORY_SPACE;

typedef struct _SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB;

typedef struct _SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB
{
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Next;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Previous;
    UINT16                            FreeCount;
    UINT8                             Reserved0[6];
    UINT64                            FreeBitmap[2];
    UINT8                             Reserved1[24];
    SYSTEM_VIRTUAL_MEMORY_SPACE       Slots[SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB];
} SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB;

COMPILE_ASSERT(sizeof(SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB) == 4096, SYSTEM_VIRTUAL_MEMORY_SLAB_SIZE_IS_4096);

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_VIRTUAL_MEMORY_SPACE SystemVirtualMemoryKernelSpace =
{
    .PageMapLevel4PhysicalAddress = 0,
    .PageMapLevel4VirtualAddress = 0
};

static SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *SystemVirtualMemorySpaceSlab = NULL_PTR;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemVirtualMemoryInitSpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace);

static VOID API SystemVirtualMemoryInitSpaceSlab(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;

    if (NULL_PTR == BootstrapInformation)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    SystemVirtualMemorySpaceSlab = NULL_PTR;
    SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress = BootstrapInformation->PageMapLevel4PhysicalAddress;
    SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress = PhysicalToVirtual(BootstrapInformation->PageMapLevel4PhysicalAddress);

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryGetKernelSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **KernelSpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == KernelSpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR != *KernelSpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *KernelSpace = &SystemVirtualMemoryKernelSpace;
Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryCreateSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddress = 0;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab = NULL_PTR;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *AllocateSlab = NULL_PTR;
    UINT16 SlotIndex = 0;
    UINT8 BitmapSelector = 0;
    UINT8 BitmapBit = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR != *VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == SystemVirtualMemorySpaceSlab)
    {
        Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, 1);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        AllocateSlab = (SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *)PhysicalToVirtual(PhysicalAddress);
        SystemVirtualMemoryInitSpaceSlab(AllocateSlab);
        SystemVirtualMemorySpaceSlab = AllocateSlab;
    }

    Slab = SystemVirtualMemorySpaceSlab;
    while ((0 == Slab->FreeCount) && (NULL_PTR != Slab->Next))
    {
        Slab = Slab->Next;
    }

    if (0 == Slab->FreeCount)
    {
        Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, 1);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        AllocateSlab = (SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *)PhysicalToVirtual(PhysicalAddress);
        SystemVirtualMemoryInitSpaceSlab(AllocateSlab);
        AllocateSlab->Previous = Slab;
        Slab->Next = AllocateSlab;
        Slab = AllocateSlab;
    }

    if (0 == Slab->FreeCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != Slab->FreeBitmap[0])
    {
        BitmapSelector = 0;
        BitmapBit = CountTrailingZeros(Slab->FreeBitmap[0]);
    }
    else
    {
        BitmapSelector = 1;
        BitmapBit = CountTrailingZeros(Slab->FreeBitmap[1]);
    }

    Slab->FreeBitmap[BitmapSelector] &= (~(1ULL << BitmapBit));
    Slab->FreeCount--;
    SlotIndex = BitmapSelector * 64 + BitmapBit;
    Status = SystemVirtualMemoryInitSpace(&Slab->Slots[SlotIndex]);
    if (E_OK != Status)
    {
        Slab->FreeBitmap[BitmapSelector] |= (1ULL << BitmapBit);
        Slab->FreeCount++;
        goto Cleanup;
    }

    *VirtualMemorySpace = &Slab->Slots[SlotIndex];

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryDestroySpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemorySwitchSpace(IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualMemorySpace->PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ASM("mov %0, %%cr3" :: "r"(VirtualMemorySpace->PageMapLevel4PhysicalAddress) : "memory");

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryMapPages
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN MEMORY_CACHE_TYPE MemoryCacheType
)
{
    STATUS Status = E_OK;
    UINT64 PagingFlags = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualMemorySpace->PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if ((0 == VirtualAddress) || (0 == PhysicalAddress) || (0 == PageCount))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_EXECUTE))
    {
        PagingFlags |= SYSTEM_PAGING_MEMORY_FLAG_EXECUTE;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_GLOBAL_ENABLED))
    {
        PagingFlags |= SYSTEM_PAGING_MEMORY_FLAG_GLOBAL_ENABLED;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE))
    {
        PagingFlags |= SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_USER_MODE))
    {
        PagingFlags |= SYSTEM_PAGING_MEMORY_FLAG_USER_MODE;
    }

    Status = SystemPagingMapPages
    (
        VirtualMemorySpace->PageMapLevel4PhysicalAddress,
        VirtualAddress,
        PhysicalAddress,
        PageCount,
        PagingFlags,
        MemoryCacheType,
        SystemPhysicalMemoryAllocatePages,
        SystemPhysicalMemoryFreePages,
        PhysicalToVirtual
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryUnmapPages
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount
)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemoryUpdateFlags
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags
)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemoryQuery
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType
)
{
    STATUS Status = E_NOT_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualMemorySpace->PageMapLevel4PhysicalAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Status = SystemPagingQuery
    (
        VirtualMemorySpace->PageMapLevel4PhysicalAddress,
        VirtualAddress,
        PhysicalAddress,
        Flags,
        MemoryCacheType,
        PhysicalToVirtual
    );

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemVirtualMemoryInitSpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
{
    STATUS Status = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;
    UINT64 *KernelPageMapLevel4 = NULL_PTR;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    VirtualMemorySpace->PageMapLevel4PhysicalAddress = 0;
    VirtualMemorySpace->PageMapLevel4VirtualAddress = 0;

    Status = SystemPhysicalMemoryAllocatePages(&VirtualMemorySpace->PageMapLevel4PhysicalAddress, 1);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    VirtualMemorySpace->PageMapLevel4VirtualAddress = PhysicalToVirtual(VirtualMemorySpace->PageMapLevel4PhysicalAddress);
    PageMapLevel4 = (UINT64 *)VirtualMemorySpace->PageMapLevel4VirtualAddress;
    KernelPageMapLevel4 = (UINT64 *)SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress;

    for (UINT64 PageMapLevel4Index = 0; PageMapLevel4Index < 256; PageMapLevel4Index ++)
    {
        PageMapLevel4[PageMapLevel4Index] = 0;
    }

    /* Copy Higher Half entries into the Virtual Region */
    for (UINT64 PageMapLevel4Index = 256; PageMapLevel4Index < 512; PageMapLevel4Index ++)
    {
        PageMapLevel4[PageMapLevel4Index] = KernelPageMapLevel4[PageMapLevel4Index];
    }

Cleanup:
    return Status;
}

static VOID API SystemVirtualMemoryInitSpaceSlab(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab)
{
    Slab->Next = NULL_PTR;
    Slab->Previous = NULL_PTR;
    Slab->FreeBitmap[0] = 0xFFFFFFFFFFFFFFFFULL;
    Slab->FreeBitmap[1] = 0x3FFFFFFFFFFFFFFFULL;
    Slab->FreeCount = SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB;
}
