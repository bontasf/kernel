/*
 * Copyright (C) 2027 Sebastiano-Florin Bonta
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

#include "system_virtual_file_system.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_heap.h"
#include "system_volume.h"
#include "system_file_system.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_VIRTUAL_FILE_SYSTEM"

/* The volume that holds this file is the root. The length is without the NUL */
#define SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE u"BONTAOS/KERNEL.BIN"
#define SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE_LENGTH ((sizeof(SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE) / sizeof(CHAR16)) - 1)

/* The bytes of a longer path do not fit in a UINT64 */
#define SYSTEM_VIRTUAL_FILE_SYSTEM_LARGEST_PATH_LENGTH (0xFFFFFFFFFFFFFFFFULL / sizeof(CHAR16))

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

/* 0 before the start, no slot has this number */
static UINT16 SystemVirtualFileSystemRootSlotIndex = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

/* "/A/./B//../C" becomes "A/C", and "/" becomes an empty path. The caller frees Normalized->Text */
static STATUS API SystemVirtualFileSystemNormalizePath(OUT FILE_SYSTEM_PATH *Normalized, IN CONST FILE_SYSTEM_PATH *Absolute);

/* E_NOT_FOUND when the volume of this slot does not hold the kernel */
static STATUS API SystemVirtualFileSystemCheckBootVolume(IN UINT16 SlotIndex);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVirtualFileSystemStart(VOID)
{
    STATUS Status = E_OK;
    STATUS CheckStatus = E_OK;
    STATUS FirstFailure = E_OK;
    CONST SYSTEM_VOLUME *Volume = NULL_PTR;
    UINT64 VolumeIndex = 0;
    UINT16 SlotIndex = 0;

    if (0 != SystemVirtualFileSystemRootSlotIndex)
    {
        LOG_ERROR(u"Start: already started");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    while ((E_OK == Status) && (0 == SystemVirtualFileSystemRootSlotIndex))
    {
        Volume = NULL_PTR;
        Status = SystemVolumeGetByIndex(&Volume, VolumeIndex);
        if (E_OK == Status)
        {
            CheckStatus = SystemFileSystemFindSlot(&SlotIndex, Volume);
            if (E_OK == CheckStatus)
            {
                CheckStatus = SystemVirtualFileSystemCheckBootVolume(SlotIndex);
            }

            if (E_OK == CheckStatus)
            {
                LOG_INFO(u"Volume %u is the root", VolumeIndex);
                SystemVirtualFileSystemRootSlotIndex = SlotIndex;
            }
            else if (E_NOT_FOUND != CheckStatus)
            {
                LOG_ERROR(u"Start: going on without volume %u, status %x", VolumeIndex, CheckStatus);
                if (E_OK == FirstFailure)
                {
                    FirstFailure = CheckStatus;
                }
            }

            VolumeIndex = VolumeIndex + 1;
        }
    }

    if ((E_NOT_FOUND == Status) && (E_OK != FirstFailure))
    {
        Status = FirstFailure;
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"Start: none of %u volumes is the root, status %x", VolumeIndex, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemVirtualFileSystemOpen(OUT OBJECT_ID *Object, OUT FILE_SYSTEM_OBJECT_INFORMATION *Information, IN CONST FILE_SYSTEM_PATH *Path)
{
    STATUS Status = E_OK;
    STATUS UndoStatus = E_OK;
    FILE_SYSTEM_PATH Normalized;
    BOOLEAN IsOpened = FALSE;

    MemorySet(&Normalized, 0, sizeof(Normalized));

    if ((NULL_PTR == Object) || (NULL_PTR == Information) || (NULL_PTR == Path))
    {
        LOG_ERROR(u"Open: object output %x, information output %x or path %x is NULL", (UINT64)Object, (UINT64)Information, (UINT64)Path);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (0 == SystemVirtualFileSystemRootSlotIndex)
    {
        LOG_ERROR(u"Open: there is no root");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemVirtualFileSystemNormalizePath(&Normalized, Path);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Open: normalizing the path failed with status %x", Status);
        goto Cleanup;
    }

    if (0 == Normalized.Length)
    {
        LOG_ERROR(u"Open: the path names the root directory");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemFileSystemOpen(Object, Information, SystemVirtualFileSystemRootSlotIndex, &Normalized);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"Open: slot %u did not open the file, status %x", (UINT64)SystemVirtualFileSystemRootSlotIndex, Status);
        goto Cleanup;
    }

    IsOpened = TRUE;

Cleanup:
    if (NULL_PTR != Normalized.Text)
    {
        UndoStatus = SystemHeapFree((VOID **)&Normalized.Text);
        if (E_OK != UndoStatus)
        {
            LOG_ERROR(u"Open: freeing the normalized path failed with status %x", UndoStatus);
            if (E_OK == Status)
            {
                Status = UndoStatus;
            }
        }
    }

    if ((E_OK != Status) && (TRUE == IsOpened))
    {
        UndoStatus = SystemFileSystemClose(Object);
        if (E_OK != UndoStatus)
        {
            LOG_ERROR(u"Open: closing the file again failed with status %x", UndoStatus);
        }
    }

    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemVirtualFileSystemNormalizePath(OUT FILE_SYSTEM_PATH *Normalized, IN CONST FILE_SYSTEM_PATH *Absolute)
{
    STATUS Status = E_OK;
    CHAR16 *Text = NULL_PTR;
    UINT64 Length = 0;
    UINT64 PartStart = 1;
    UINT64 PartLength = 0;

    if ((NULL_PTR == Normalized) || (NULL_PTR == Absolute))
    {
        LOG_ERROR(u"NormalizePath: normalized output %x or path %x is NULL", (UINT64)Normalized, (UINT64)Absolute);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != Normalized->Text)
    {
        LOG_ERROR(u"NormalizePath: normalized output is not NULL on entry: %x", (UINT64)Normalized->Text);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((NULL_PTR == Absolute->Text) || (0 == Absolute->Length) || (Absolute->Length > SYSTEM_VIRTUAL_FILE_SYSTEM_LARGEST_PATH_LENGTH))
    {
        LOG_ERROR(u"NormalizePath: the path has text %x and %u characters", (UINT64)Absolute->Text, Absolute->Length);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (FILE_SYSTEM_PATH_SEPARATOR != Absolute->Text[0])
    {
        LOG_ERROR(u"NormalizePath: the path does not start at the root");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemHeapAllocate((VOID **)&Text, Absolute->Length * sizeof(*Absolute->Text));
    if (E_OK != Status)
    {
        LOG_ERROR(u"NormalizePath: no memory for %u characters, status %x", Absolute->Length, Status);
        goto Cleanup;
    }

    for (UINT64 Index = 1; Index <= Absolute->Length; Index ++)
    {
        if ((Index == Absolute->Length) || (FILE_SYSTEM_PATH_SEPARATOR == Absolute->Text[Index]))
        {
            PartLength = Index - PartStart;

            if ((2 == PartLength) && (u'.' == Absolute->Text[PartStart]) && (u'.' == Absolute->Text[PartStart + 1]))
            {
                while ((0 != Length) && (FILE_SYSTEM_PATH_SEPARATOR != Text[Length - 1]))
                {
                    Length = Length - 1;
                }
                if (0 != Length)
                {
                    Length = Length - 1;
                }
            }
            else
            {
                if ((0 != PartLength) && ((1 != PartLength) || (u'.' != Absolute->Text[PartStart])))
                {
                    if (0 != Length)
                    {
                        Text[Length] = FILE_SYSTEM_PATH_SEPARATOR;
                        Length = Length + 1;
                    }
                    MemoryCopy(&Text[Length], &Absolute->Text[PartStart], PartLength * sizeof(*Text));
                    Length = Length + PartLength;
                }
            }

            PartStart = Index + 1;
        }
    }

    Normalized->Text = Text;
    Normalized->Length = Length;

Cleanup:
    return Status;
}

static STATUS API SystemVirtualFileSystemCheckBootVolume(IN UINT16 SlotIndex)
{
    STATUS Status = E_OK;
    FILE_SYSTEM_PATH Path = {SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE, SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE_LENGTH};
    FILE_SYSTEM_OBJECT_INFORMATION Information;
    OBJECT_ID Object;

    if (0 == SlotIndex)
    {
        LOG_ERROR(u"CheckBootVolume: slot 0 does not exist");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemFileSystemOpen(&Object, &Information, SlotIndex, &Path);
    if (E_NOT_FOUND == Status)
    {
        goto Cleanup;
    }
    else if (E_OK != Status)
    {
        LOG_ERROR(u"CheckBootVolume: opening %s in slot %u failed with status %x", SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE, (UINT64)SlotIndex, Status);
        goto Cleanup;
    }

    Status = SystemFileSystemClose(&Object);
    if (E_OK != Status)
    {
        LOG_ERROR(u"CheckBootVolume: closing %s failed with status %x", SYSTEM_VIRTUAL_FILE_SYSTEM_BOOT_FILE, Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}
