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
#include "system_log.h"
#include "system_paging.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_VIRTUAL_MEMORY"

#define SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB (126ULL)

#define SYSTEM_VIRTUAL_MEMORY_ROOT_ADDRESS_MASK (0x000FFFFFFFFFF000ULL)
#define SYSTEM_VIRTUAL_MEMORY_LOWER_HALF_ROOT_ENTRY_COUNT (256ULL)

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

static STATUS API SystemVirtualMemoryCheckSpace(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace);

static STATUS API SystemVirtualMemoryCheckHalf
(
    IN CONST CHAR16 *FunctionName,
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress
);

static STATUS API SystemVirtualMemoryToPagingFlags(IN CONST CHAR16 *FunctionName, IN UINT64 Flags, OUT UINT64 *PagingFlags);

static STATUS API SystemVirtualMemoryFromPagingFlags(IN UINT64 PagingFlags, OUT UINT64 *Flags);

static STATUS API SystemVirtualMemoryCreateSpaceInZone
(
    IN CONST CHAR16 *FunctionName,
    OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace,
    IN BOOLEAN Below4GiB
);

static STATUS API SystemVirtualMemoryInitSpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace, IN BOOLEAN Below4GiB);

static STATUS API SystemVirtualMemoryInitSpaceSlab(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab);

static STATUS API SystemVirtualMemoryFindSpaceSlot
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB **Slab,
    OUT UINT64 *SlotIndex
);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation)
{
    STATUS Status = E_OK;
    UINT64 LoadedPageMapLevel4 = 0;
    UINT64 *PageMapLevel4 = NULL_PTR;

    if (NULL_PTR == BootstrapInformation)
    {
        LOG_ERROR(u"Init: bootstrap information is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == BootstrapInformation->PageMapLevel4PhysicalAddress) || (0 != (BootstrapInformation->PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"Init: root table %x is 0 or not page aligned", BootstrapInformation->PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"Init: already initialized with root table %x", SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    ASM("mov %%cr3, %0" : "=r"(LoadedPageMapLevel4));
    if ((LoadedPageMapLevel4 & SYSTEM_VIRTUAL_MEMORY_ROOT_ADDRESS_MASK) != BootstrapInformation->PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"Init: the loaded root table %x is not the bootstrap's %x", LoadedPageMapLevel4, BootstrapInformation->PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    SystemVirtualMemorySpaceSlab = NULL_PTR;
    SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress = BootstrapInformation->PageMapLevel4PhysicalAddress;
    SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress = PhysicalToVirtual(BootstrapInformation->PageMapLevel4PhysicalAddress);

    /* The lower half held the image at its load address for the jump; the kernel space keeps none */
    PageMapLevel4 = (UINT64 *)SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress;
    for (UINT64 PageMapLevel4Index = 0; PageMapLevel4Index < SYSTEM_VIRTUAL_MEMORY_LOWER_HALF_ROOT_ENTRY_COUNT; PageMapLevel4Index ++)
    {
        PageMapLevel4[PageMapLevel4Index] = 0;
    }

    ASM("mov %0, %%cr3" : : "r"(LoadedPageMapLevel4) : "memory");

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryGetKernelSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **KernelSpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == KernelSpace)
    {
        LOG_ERROR(u"GetKernelSpace: kernel space output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *KernelSpace)
    {
        LOG_ERROR(u"GetKernelSpace: kernel space output is not NULL on entry");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"GetKernelSpace: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    *KernelSpace = &SystemVirtualMemoryKernelSpace;

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryCreateSpace(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"CreateSpace: space output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *VirtualMemorySpace)
    {
        LOG_ERROR(u"CreateSpace: space output is not NULL on entry: %x", (UINT64)*VirtualMemorySpace);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCreateSpaceInZone(u"CreateSpace", VirtualMemorySpace, FALSE);

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryCreateSpaceBelow4GiB(OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"CreateSpaceBelow4GiB: space output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *VirtualMemorySpace)
    {
        LOG_ERROR(u"CreateSpaceBelow4GiB: space output is not NULL on entry: %x", (UINT64)*VirtualMemorySpace);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCreateSpaceInZone(u"CreateSpaceBelow4GiB", VirtualMemorySpace, TRUE);

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryDestroySpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    STATUS Status = E_OK;
    STATUS RootStatus = E_OK;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab = NULL_PTR;
    UINT64 SlotIndex = 0;
    PHYSICAL_ADDRESS PageMapLevel4PhysicalAddress = 0;
    UINT64 LoadedPageMapLevel4 = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"DestroySpace: space pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *VirtualMemorySpace)
    {
        LOG_ERROR(u"DestroySpace: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (&SystemVirtualMemoryKernelSpace == *VirtualMemorySpace)
    {
        LOG_ERROR(u"DestroySpace: the kernel space cannot be destroyed");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryFindSpaceSlot(*VirtualMemorySpace, &Slab, &SlotIndex);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"DestroySpace", *VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    PageMapLevel4PhysicalAddress = (*VirtualMemorySpace)->PageMapLevel4PhysicalAddress;
    ASM("mov %%cr3, %0" : "=r"(LoadedPageMapLevel4));
    if (PageMapLevel4PhysicalAddress == (LoadedPageMapLevel4 & SYSTEM_VIRTUAL_MEMORY_ROOT_ADDRESS_MASK))
    {
        LOG_ERROR(u"DestroySpace: space %x is loaded on this core", (UINT64)*VirtualMemorySpace);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemPagingDestroyLowerHalf(PageMapLevel4PhysicalAddress, SystemPhysicalMemoryFreePages, PhysicalToVirtual);
    if (E_OK != Status)
    {
        LOG_ERROR(u"DestroySpace: tearing down the lower half of space %x reported status %x", (UINT64)*VirtualMemorySpace, Status);
    }

    RootStatus = SystemPhysicalMemoryFreePages(&PageMapLevel4PhysicalAddress);
    if (E_OK != RootStatus)
    {
        LOG_ERROR(u"DestroySpace: freeing root table %x failed with status %x", (*VirtualMemorySpace)->PageMapLevel4PhysicalAddress, RootStatus);
        if (E_OK == Status)
        {
            Status = RootStatus;
        }
    }

    (*VirtualMemorySpace)->PageMapLevel4PhysicalAddress = 0;
    (*VirtualMemorySpace)->PageMapLevel4VirtualAddress = 0;
    Slab->FreeBitmap[SlotIndex / 64] |= 1ULL << (SlotIndex % 64);
    Slab->FreeCount++;
    *VirtualMemorySpace = NULL_PTR;

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemorySwitchSpace(IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"SwitchSpace: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"SwitchSpace", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    ASM("mov %0, %%cr3" :: "r"(VirtualMemorySpace->PageMapLevel4PhysicalAddress) : "memory");

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryGetPageMapLevel4PhysicalAddress
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    OUT PHYSICAL_ADDRESS *PageMapLevel4PhysicalAddress
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"GetPageMapLevel4PhysicalAddress: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"GetPageMapLevel4PhysicalAddress", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"GetPageMapLevel4PhysicalAddress: root table output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != *PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"GetPageMapLevel4PhysicalAddress: root table output is not 0 on entry: %x", *PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    *PageMapLevel4PhysicalAddress = VirtualMemorySpace->PageMapLevel4PhysicalAddress;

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
        LOG_ERROR(u"MapPages: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"MapPages", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckHalf(u"MapPages", VirtualMemorySpace, VirtualAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 == VirtualAddress)
    {
        LOG_ERROR(u"MapPages: virtual address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == PhysicalAddress)
    {
        LOG_ERROR(u"MapPages: physical address is 0");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryToPagingFlags(u"MapPages", Flags, &PagingFlags);
    if (E_OK != Status)
    {
        goto Cleanup;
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
        PhysicalToVirtual
    );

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
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"UnmapPages: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"UnmapPages", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckHalf(u"UnmapPages", VirtualMemorySpace, VirtualAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPagingUnmapPages
    (
        VirtualMemorySpace->PageMapLevel4PhysicalAddress,
        VirtualAddress,
        PageCount,
        PhysicalToVirtual
    );

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryUpdateFlags
(
    IN SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags
)
{
    STATUS Status = E_OK;
    UINT64 PagingFlags = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"UpdateFlags: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"UpdateFlags", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckHalf(u"UpdateFlags", VirtualMemorySpace, VirtualAddress);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemVirtualMemoryToPagingFlags(u"UpdateFlags", Flags, &PagingFlags);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPagingUpdateFlags
    (
        VirtualMemorySpace->PageMapLevel4PhysicalAddress,
        VirtualAddress,
        PageCount,
        PagingFlags,
        PhysicalToVirtual
    );

Cleanup:
    return Status;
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
    STATUS Status = E_OK;
    UINT64 PagingFlags = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"Query: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemVirtualMemoryCheckSpace(u"Query", VirtualMemorySpace);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemPagingQuery
    (
        VirtualMemorySpace->PageMapLevel4PhysicalAddress,
        VirtualAddress,
        PhysicalAddress,
        &PagingFlags,
        MemoryCacheType,
        PhysicalToVirtual
    );
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR != Flags)
    {
        Status = SystemVirtualMemoryFromPagingFlags(PagingFlags, Flags);
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemVirtualMemoryCheckSpace(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckSpace: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"%s: space is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == VirtualMemorySpace->PageMapLevel4PhysicalAddress) || (0 != (VirtualMemorySpace->PageMapLevel4PhysicalAddress % SYSTEM_MEMORY_PAGE_SIZE)))
    {
        LOG_ERROR(u"%s: space has root table %x, 0 or not page aligned", FunctionName, VirtualMemorySpace->PageMapLevel4PhysicalAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryCheckHalf
(
    IN CONST CHAR16 *FunctionName,
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckHalf: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"%s: space is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((VirtualAddress >= SYSTEM_MEMORY_HIGHER_HALF_START) && (&SystemVirtualMemoryKernelSpace != VirtualMemorySpace))
    {
        LOG_ERROR(u"%s: %x is in the kernel half, which only the kernel space maps", FunctionName, VirtualAddress);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryToPagingFlags(IN CONST CHAR16 *FunctionName, IN UINT64 Flags, OUT UINT64 *PagingFlags)
{
    STATUS Status = E_OK;
    UINT64 Result = 0;
    UINT64 KnownFlags = SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE | SYSTEM_VIRTUAL_MEMORY_FLAG_EXECUTE |
                        SYSTEM_VIRTUAL_MEMORY_FLAG_USER_MODE;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"ToPagingFlags: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == PagingFlags)
    {
        LOG_ERROR(u"%s: paging flags output is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (Flags & ~KnownFlags))
    {
        LOG_ERROR(u"%s: unknown flags %x", FunctionName, Flags & ~KnownFlags);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE))
    {
        Result |= SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_EXECUTE))
    {
        Result |= SYSTEM_PAGING_MEMORY_FLAG_EXECUTE;
    }

    if (0 != (Flags & SYSTEM_VIRTUAL_MEMORY_FLAG_USER_MODE))
    {
        Result |= SYSTEM_PAGING_MEMORY_FLAG_USER_MODE;
    }

    *PagingFlags = Result;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryFromPagingFlags(IN UINT64 PagingFlags, OUT UINT64 *Flags)
{
    STATUS Status = E_OK;
    UINT64 Result = 0;

    if (NULL_PTR == Flags)
    {
        LOG_ERROR(u"FromPagingFlags: flags output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 != (PagingFlags & SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE))
    {
        Result |= SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE;
    }

    if (0 != (PagingFlags & SYSTEM_PAGING_MEMORY_FLAG_EXECUTE))
    {
        Result |= SYSTEM_VIRTUAL_MEMORY_FLAG_EXECUTE;
    }

    if (0 != (PagingFlags & SYSTEM_PAGING_MEMORY_FLAG_USER_MODE))
    {
        Result |= SYSTEM_VIRTUAL_MEMORY_FLAG_USER_MODE;
    }

    *Flags = Result;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryCreateSpaceInZone
(
    IN CONST CHAR16 *FunctionName,
    OUT SYSTEM_VIRTUAL_MEMORY_SPACE **VirtualMemorySpace,
    IN BOOLEAN Below4GiB
)
{
    STATUS Status = E_OK;
    PHYSICAL_ADDRESS PhysicalAddress = 0;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab = NULL_PTR;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *AllocateSlab = NULL_PTR;
    UINT16 SlotIndex = 0;
    UINT8 BitmapSelector = 0;
    UINT8 BitmapBit = 0;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CreateSpaceInZone: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((TRUE != Below4GiB) && (FALSE != Below4GiB))
    {
        LOG_ERROR(u"%s: below 4 GiB is neither TRUE nor FALSE: %u", FunctionName, (UINT64)Below4GiB);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"%s: space output is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *VirtualMemorySpace)
    {
        LOG_ERROR(u"%s: space output is not NULL on entry", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemVirtualMemoryKernelSpace.PageMapLevel4PhysicalAddress)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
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
        Status = SystemVirtualMemoryInitSpaceSlab(AllocateSlab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
        SystemVirtualMemorySpaceSlab = AllocateSlab;
    }

    Slab = SystemVirtualMemorySpaceSlab;
    while ((0 == Slab->FreeCount) && (NULL_PTR != Slab->Next))
    {
        Slab = Slab->Next;
    }

    if (0 == Slab->FreeCount)
    {
        PhysicalAddress = 0;
        Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, 1);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        AllocateSlab = (SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *)PhysicalToVirtual(PhysicalAddress);
        Status = SystemVirtualMemoryInitSpaceSlab(AllocateSlab);
        if (E_OK != Status)
        {
            goto Cleanup;
        }
        AllocateSlab->Previous = Slab;
        Slab->Next = AllocateSlab;
        Slab = AllocateSlab;
    }

    if (0 != Slab->FreeBitmap[0])
    {
        BitmapSelector = 0;
        BitmapBit = CountTrailingZeros(Slab->FreeBitmap[0]);
    }
    else if (0 != Slab->FreeBitmap[1])
    {
        BitmapSelector = 1;
        BitmapBit = CountTrailingZeros(Slab->FreeBitmap[1]);
    }
    else
    {
        LOG_ERROR(u"%s: slab reports %u free slots but its bitmap is empty", FunctionName, (UINT64)Slab->FreeCount);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Slab->FreeBitmap[BitmapSelector] &= ~(1ULL << BitmapBit);
    Slab->FreeCount--;
    SlotIndex = (BitmapSelector * 64) + BitmapBit;
    Status = SystemVirtualMemoryInitSpace(&Slab->Slots[SlotIndex], Below4GiB);
    if (E_OK != Status)
    {
        Slab->FreeBitmap[BitmapSelector] |= 1ULL << BitmapBit;
        Slab->FreeCount++;
        goto Cleanup;
    }

    *VirtualMemorySpace = &Slab->Slots[SlotIndex];

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryInitSpace(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace, IN BOOLEAN Below4GiB)
{
    STATUS Status = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;
    UINT64 *KernelPageMapLevel4 = NULL_PTR;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"InitSpace: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((TRUE != Below4GiB) && (FALSE != Below4GiB))
    {
        LOG_ERROR(u"InitSpace: below 4 GiB is neither TRUE nor FALSE: %u", (UINT64)Below4GiB);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemVirtualMemoryKernelSpace.PageMapLevel4VirtualAddress)
    {
        LOG_ERROR(u"InitSpace: the kernel space is not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    VirtualMemorySpace->PageMapLevel4PhysicalAddress = 0;
    VirtualMemorySpace->PageMapLevel4VirtualAddress = 0;

    if (TRUE == Below4GiB)
    {
        Status = SystemPhysicalMemoryAllocatePagesBelow4GiB(&VirtualMemorySpace->PageMapLevel4PhysicalAddress, 1);
    }
    else
    {
        Status = SystemPhysicalMemoryAllocatePages(&VirtualMemorySpace->PageMapLevel4PhysicalAddress, 1);
    }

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

    /* Every space shares the kernel half */
    for (UINT64 PageMapLevel4Index = 256; PageMapLevel4Index < 512; PageMapLevel4Index ++)
    {
        PageMapLevel4[PageMapLevel4Index] = KernelPageMapLevel4[PageMapLevel4Index];
    }

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryInitSpaceSlab(IN OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *Slab)
{
    STATUS Status = E_OK;

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"InitSpaceSlab: slab is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Slab->Next = NULL_PTR;
    Slab->Previous = NULL_PTR;
    Slab->FreeBitmap[0] = 0xFFFFFFFFFFFFFFFFULL;
    Slab->FreeBitmap[1] = 0x3FFFFFFFFFFFFFFFULL;
    Slab->FreeCount = SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualMemoryFindSpaceSlot
(
    IN CONST SYSTEM_VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    OUT SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB **Slab,
    OUT UINT64 *SlotIndex
)
{
    STATUS Status = E_OK;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *CurrentSlab = SystemVirtualMemorySpaceSlab;
    SYSTEM_VIRTUAL_MEMORY_SPACE_SLAB *FoundSlab = NULL_PTR;
    UINT64 Offset = 0;
    UINT64 Index = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        LOG_ERROR(u"FindSpaceSlot: space is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Slab)
    {
        LOG_ERROR(u"FindSpaceSlot: slab output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Slab)
    {
        LOG_ERROR(u"FindSpaceSlot: slab output is not NULL on entry");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SlotIndex)
    {
        LOG_ERROR(u"FindSpaceSlot: slot index output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    while ((NULL_PTR != CurrentSlab) && (NULL_PTR == FoundSlab))
    {
        if (((UINT64)VirtualMemorySpace >= (UINT64)&CurrentSlab->Slots[0]) &&
            ((UINT64)VirtualMemorySpace < (UINT64)&CurrentSlab->Slots[SYSTEM_VIRTUAL_MEMORY_SLOTS_PER_SLAB]))
        {
            FoundSlab = CurrentSlab;
        }

        CurrentSlab = CurrentSlab->Next;
    }

    if (NULL_PTR == FoundSlab)
    {
        LOG_ERROR(u"FindSpaceSlot: %x is not a space record", (UINT64)VirtualMemorySpace);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Offset = (UINT64)VirtualMemorySpace - (UINT64)&FoundSlab->Slots[0];
    if (0 != (Offset % sizeof(SYSTEM_VIRTUAL_MEMORY_SPACE)))
    {
        LOG_ERROR(u"FindSpaceSlot: %x is not on a slot boundary", (UINT64)VirtualMemorySpace);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Index = Offset / sizeof(SYSTEM_VIRTUAL_MEMORY_SPACE);
    if (0 != (FoundSlab->FreeBitmap[Index / 64] & (1ULL << (Index % 64))))
    {
        LOG_ERROR(u"FindSpaceSlot: slot %u of the space slab is not in use", Index);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    *Slab = FoundSlab;
    *SlotIndex = Index;

Cleanup:
    return Status;
}
