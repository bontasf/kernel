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

#include "system_virtual_memory.h"

#include "utils.h"
#include "system_physical_memory.h"
#include "msr.h"
#include "system_log.h"
#include "system_paging.h"

#define MODULE_TAG u"SYSTEM_VIRTUAL_MEMORY"

#define HIGHER_HALF_DIRECT_MAP_VIRTUAL_BASE_ADDRESS     (0xFFFF800000000000ULL)
#define HIGHER_HALF_KERNEL_IMAGE                        (0xFFFFFFFF80000000ULL)
#define HIGHER_HALF_KERNEL_STACK                        (0xFFFFFFFFFFFFF000ULL)
#define HIGHER_HALF_KERNEL_STACK_SIZE                   (16 * 1024)
#define HIGHER_HALF_KERNEL_STACK_BASE                   (HIGHER_HALF_KERNEL_STACK - HIGHER_HALF_KERNEL_STACK_SIZE)

#define SLOT_PER_SLAB (126ULL)

typedef struct _VIRTUAL_MEMORY_SPACE
{
    UINT64 PageMapLevel4PhysicalAddress;
    UINT64 PageMapLevel4VirtualAddress;
    UINT64 Flags;
    UINT32 ReferenceCount;
} VIRTUAL_MEMORY_SPACE;

typedef struct _VIRTUAL_MEMORY_SPACE_SLAB VIRTUAL_MEMORY_SPACE_SLAB;

typedef struct _VIRTUAL_MEMORY_SPACE_SLAB
{
    VIRTUAL_MEMORY_SPACE_SLAB *Next;
    VIRTUAL_MEMORY_SPACE_SLAB *Previous;
    UINT16                     FreeCount;
    UINT8                      Reserved0[6];
    UINT64                     FreeBitmap[2];
    UINT8                      Reserved1[24];
    VIRTUAL_MEMORY_SPACE       Slots[SLOT_PER_SLAB];
} VIRTUAL_MEMORY_SPACE_SLAB;

COMPILE_ASSERT(sizeof(VIRTUAL_MEMORY_SPACE_SLAB) == 4096, VIRTUAL_MEMORY_SLAB_SIZE_IS_4096);

VIRTUAL_MEMORY_SPACE KernelMemorySpace =
{
    .PageMapLevel4PhysicalAddress = 0,
    .PageMapLevel4VirtualAddress = 0,
    .ReferenceCount = 0,
    .Flags = 0
};

static STATUS API InitVirtualMemorySpace(IN OUT VIRTUAL_MEMORY_SPACE *VirtualMemorySpace);

static VOID API InitVirtualMemorySpaceSlab(IN OUT VIRTUAL_MEMORY_SPACE_SLAB* Slab);

static BOOLEAN API IsUserspaceAddress(CONST UINT64 VirtualAddress);

extern STATUS API HigherHafKernelEntry(VOID);

UINT64 KernelBaseAddress = 0;

extern UINT64 KernelDirectMappingVirtualOffset;
extern STATUS API SystemPhysicalMemoryInternalVirtualSwitch(UINT64 VirtualBase);

static VIRTUAL_MEMORY_SPACE_SLAB *VirtualMemorySpaceSlab;

STATUS API SystemVirtualMemoryInit(IN SYSTEM_MEMORY *SystemMemory)
{
    STATUS Status = E_OK;

    if (NULL_PTR == SystemMemory)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemVirtualMemoryCreateSpace(OUT VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    STATUS Status = E_OK;
    UINT64 PhysicalAddress = 0;
    VIRTUAL_MEMORY_SPACE_SLAB *Slab = NULL_PTR;
    VIRTUAL_MEMORY_SPACE_SLAB *AllocateSlab = NULL_PTR;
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

    if (NULL_PTR == VirtualMemorySpaceSlab)
    {
        Status = SystemPhysicalMemoryAllocatePages(&PhysicalAddress, 1);
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        AllocateSlab = (VIRTUAL_MEMORY_SPACE_SLAB *)(HIGHER_HALF_DIRECT_MAP_VIRTUAL_BASE_ADDRESS + PhysicalAddress);
        InitVirtualMemorySpaceSlab(AllocateSlab);
        VirtualMemorySpaceSlab = AllocateSlab;
    }

    Slab = VirtualMemorySpaceSlab;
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

        AllocateSlab = (VIRTUAL_MEMORY_SPACE_SLAB *)(HIGHER_HALF_DIRECT_MAP_VIRTUAL_BASE_ADDRESS + PhysicalAddress);
        InitVirtualMemorySpaceSlab(AllocateSlab);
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
    Status = InitVirtualMemorySpace(&Slab->Slots[SlotIndex]);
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

STATUS API SystemVirtualMemoryDestroySpace(IN OUT VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemorySwitchSpace(IN CONST VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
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

STATUS API SystemVirtualMemoryGetCurrentSpace(OUT VIRTUAL_MEMORY_SPACE **VirtualMemorySpace)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemoryMapPages(IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace, IN UINT64 VirtualAddress, IN UINT64 PhysicalAddress, IN UINT64 PageCount, IN UINT64 Flags, IN MEMORY_CACHE_TYPE MemoryCacheType)
{
    STATUS Status = E_OK;
    UINT64 CurrentPhysicalAddress = 0;
    UINT64 CurrentVirtualAddress = 0;
    UINT64 FailedMapIndex = 0;
    UINT64 PageTableEntry = 0;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (VirtualAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 != (PhysicalAddress % PHYSICAL_MEMORY_PAGE_SIZE))
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == PageCount)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

Cleanup:
    if (E_OK != Status)
    {
        SystemVirtualMemoryUnmapPages(VirtualMemorySpace, VirtualAddress, FailedMapIndex);
    }

    return Status;
}

STATUS API SystemVirtualMemoryUnmapPages(IN VIRTUAL_MEMORY_SPACE* VirtualMemorySpace, IN UINT64 VirtualAddress, IN UINT64 PageCount)
{
    return E_NOT_OK;
}

STATUS API SystemVirtualMemoryUpdateFlags(IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace, IN UINT64 VirtualAddress, IN UINT64 PageCount, IN UINT64 Flags, MEMORY_CACHE_TYPE MemoryCacheType)
{
    return E_NOT_OK;
}


STATUS API SystemVirtualMemoryQuery
(
    IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN UINT64 VirtualAddress,
    OUT OPTIONAL UINT64 *PhysicalAddress,
    OUT OPTIONAL OPTIONAL UINT64* Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType
)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != PhysicalAddress)
        {
            *PhysicalAddress = 0ULL;
        }
        if (NULL_PTR != Flags)
        {
            *Flags = 0ULL;
        }
    }
    return Status;
}

STATUS API SystemVirtualMemoryIsMapped(IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace, IN UINT64 VirtualAddress, OUT BOOLEAN *IsMapped)
{
    STATUS Status = E_OK;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == IsMapped)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == VirtualAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API InitVirtualMemorySpace(IN OUT VIRTUAL_MEMORY_SPACE *VirtualMemorySpace)
{
    STATUS Status = E_OK;
    UINT64 *PageMapLevel4 = NULL_PTR;
    UINT64 *KernelPageMapLevel4 = NULL_PTR;

    if (NULL_PTR == VirtualMemorySpace)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (0 == KernelMemorySpace.PageMapLevel4VirtualAddress)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    VirtualMemorySpace->PageMapLevel4PhysicalAddress = 0;
    VirtualMemorySpace->PageMapLevel4VirtualAddress = 0;
    VirtualMemorySpace->Flags = 0;
    VirtualMemorySpace->ReferenceCount = 0;

    Status = SystemPhysicalMemoryAllocatePages(&VirtualMemorySpace->PageMapLevel4PhysicalAddress, 1);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    VirtualMemorySpace->PageMapLevel4VirtualAddress = HIGHER_HALF_DIRECT_MAP_VIRTUAL_BASE_ADDRESS + VirtualMemorySpace->PageMapLevel4PhysicalAddress;
    PageMapLevel4 = (UINT64 *)VirtualMemorySpace->PageMapLevel4VirtualAddress;
    KernelPageMapLevel4 = (UINT64 *)KernelMemorySpace.PageMapLevel4VirtualAddress;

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

static VOID API InitVirtualMemorySpaceSlab(IN OUT VIRTUAL_MEMORY_SPACE_SLAB* Slab)
{
    Slab->Next = NULL_PTR;
    Slab->Previous = NULL_PTR;
    Slab->FreeBitmap[0] = 0xFFFFFFFFFFFFFFFFULL;
    Slab->FreeBitmap[1] = 0x3FFFFFFFFFFFFFFFULL;
    Slab->FreeCount = SLOT_PER_SLAB;
}

static BOOLEAN API IsUserspaceAddress(CONST UINT64 VirtualAddress)
{
    return VirtualAddress < HIGHER_HALF_DIRECT_MAP_VIRTUAL_BASE_ADDRESS;
}
