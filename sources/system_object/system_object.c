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

#include "system_object.h"

#include "status.h"
#include "utils.h"
#include "system_log.h"
#include "system_heap.h"
#include "system_slab.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_OBJECT"

#define SYSTEM_OBJECT_LAST_ID   (0xFFFFFFFFFFFFFFFF)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef enum _SYSTEM_OBJECT_STATE
{
    SystemObjectStateNone = 0,

    /* The driver has not answered Open yet */
    SystemObjectStateOpening,
    SystemObjectStateLive,
    SystemObjectStateClosing
} SYSTEM_OBJECT_STATE;

typedef struct _SYSTEM_OBJECT SYSTEM_OBJECT;

typedef struct _SYSTEM_OBJECT
{
    SYSTEM_OBJECT *Next;
    OBJECT_ID Id;
    SYSTEM_OBJECT_STATE State;
    SYSTEM_OBJECT_OWNER Owner;

    /* Calls that use the object now */
    UINT64 CallerCount;

    /* What was opened. A new driver in the slot opens the object again from it */
    VOID *Record;
    UINT64 RecordByteCount;
} SYSTEM_OBJECT;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemObjectEntryRecordCache = NULL_PTR;

static SYSTEM_OBJECT *SystemObjects = NULL_PTR;

/* Object 0 does not exist */
static UINT64 SystemObjectLastId = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

/* The caller names itself for the log. E_OBJECT_STALE for a number whose object is gone */
static STATUS API SystemObjectFind(IN CONST CHAR16 *FunctionName, IN CONST OBJECT_ID *Object, OUT SYSTEM_OBJECT **Entry);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemObjectInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemObjectEntryRecordCache)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&KernelArena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: reading the kernel's arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemObjectEntryRecordCache, KernelArena, u"OBJECT", sizeof(SYSTEM_OBJECT));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the object entry cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemObjectCreate(OUT OBJECT_ID *Object, IN UINT16 SlotIndex, IN CONST VOID *Record, IN UINT64 RecordByteCount)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;

    if (NULL_PTR == SystemObjectEntryRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Object) || (NULL_PTR == Record))
    {
        LOG_ERROR(u"Create: object output %x or record %x is NULL", (UINT64)Object, (UINT64)Record);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == SlotIndex) || (0 == RecordByteCount))
    {
        LOG_ERROR(u"Create: slot %u or a record of %u bytes is not usable", (UINT64)SlotIndex, RecordByteCount);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (SYSTEM_OBJECT_LAST_ID == SystemObjectLastId)
    {
        LOG_ERROR(u"Create: all object numbers are used");
        Status = E_OUT_OF_MEMORY;
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemObjectEntryRecordCache, (VOID **)&Entry);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the entry failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(Entry, 0, sizeof(*Entry));
    Status = SystemHeapAllocate(&Entry->Record, RecordByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: no memory for a record of %u bytes, status %x", RecordByteCount, Status);
        goto Cleanup;
    }

    Entry->RecordByteCount = RecordByteCount;
    Entry->Owner.SlotIndex = SlotIndex;
    Entry->State = SystemObjectStateOpening;

    SystemObjectLastId = SystemObjectLastId + 1;
    Entry->Id.Value = SystemObjectLastId;

    Entry->Next = SystemObjects;
    SystemObjects = Entry;

    MemoryCopy(Object, &Entry->Id, sizeof(*Object));
    MemoryCopy(Entry->Record, Record, RecordByteCount);

Cleanup:
    if (E_OK != Status)
    {
        if (NULL_PTR != Entry)
        {
            if (NULL_PTR != Entry->Record)
            {
                FreeStatus = SystemHeapFree((VOID **)&Entry->Record);
                if (E_OK != FreeStatus)
                {
                    LOG_ERROR(u"Create: freeing the entry record failed with status %x", FreeStatus);
                }
            }

            FreeStatus = SystemSlabFree(SystemObjectEntryRecordCache, (VOID **)&Entry);
            if (E_OK != FreeStatus)
            {
                LOG_ERROR(u"Create: freeing the entry failed with status %x", FreeStatus);
            }
        }
    }

    return Status;
}

STATUS API SystemObjectSetOwner(IN CONST OBJECT_ID *Object, IN CONST DRIVER_CONTEXT *Context, IN CONST DRIVER_COOKIE *Cookie)
{
    STATUS Status = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;

    if ((NULL_PTR == Object) || (NULL_PTR == Context) || (NULL_PTR == Cookie))
    {
        LOG_ERROR(u"SetOwner: object %x, context %x or cookie %x is NULL", (UINT64)Object, (UINT64)Context, (UINT64)Cookie);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectFind(u"SetOwner", Object, &Entry);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemObjectStateOpening != Entry->State)
    {
        LOG_ERROR(u"SetOwner: object %u is in state %u, not opening", Object->Value, (UINT64)Entry->State);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    MemoryCopy(&Entry->Owner.Context, Context, sizeof(Entry->Owner.Context));
    MemoryCopy(&Entry->Owner.Cookie, Cookie, sizeof(Entry->Owner.Cookie));
    Entry->State = SystemObjectStateLive;

Cleanup:
    return Status;
}

STATUS API SystemObjectAcquire(OUT SYSTEM_OBJECT_OWNER *Owner, IN CONST OBJECT_ID *Object)
{
    STATUS Status = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;

    if ((NULL_PTR == Owner) || (NULL_PTR == Object))
    {
        LOG_ERROR(u"Acquire: owner output %x or object %x is NULL", (UINT64)Owner, (UINT64)Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectFind(u"Acquire", Object, &Entry);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemObjectStateLive != Entry->State)
    {
        LOG_ERROR(u"Acquire: object %u is in state %u, not live", Object->Value, (UINT64)Entry->State);
        Status = E_OBJECT_STALE;
        goto Cleanup;
    }

    Entry->CallerCount = Entry->CallerCount + 1;
    MemoryCopy(Owner, &Entry->Owner, sizeof(*Owner));

Cleanup:
    return Status;
}

STATUS API SystemObjectRelease(IN CONST OBJECT_ID *Object)
{
    STATUS Status = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"Release: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectFind(u"Release", Object, &Entry);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (0 == Entry->CallerCount)
    {
        LOG_ERROR(u"Release: nobody uses object %u", Object->Value);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Entry->CallerCount = Entry->CallerCount - 1;

Cleanup:
    return Status;
}

STATUS API SystemObjectBeginClose(OUT SYSTEM_OBJECT_OWNER *Owner, IN CONST OBJECT_ID *Object)
{
    STATUS Status = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;

    if ((NULL_PTR == Owner) || (NULL_PTR == Object))
    {
        LOG_ERROR(u"BeginClose: owner output %x or object %x is NULL", (UINT64)Owner, (UINT64)Object);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectFind(u"BeginClose", Object, &Entry);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemObjectStateLive != Entry->State)
    {
        LOG_ERROR(u"BeginClose: object %u is in state %u, not live", Object->Value, (UINT64)Entry->State);
        Status = E_OBJECT_STALE;
        goto Cleanup;
    }

    if (0 != Entry->CallerCount)
    {
        LOG_ERROR(u"BeginClose: %u calls still use object %u", Entry->CallerCount, Object->Value);
        Status = E_BUSY;
        goto Cleanup;
    }

    Entry->State = SystemObjectStateClosing;
    MemoryCopy(Owner, &Entry->Owner, sizeof(*Owner));

Cleanup:
    return Status;
}

STATUS API SystemObjectDestroy(IN CONST OBJECT_ID *Object)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    SYSTEM_OBJECT *Entry = NULL_PTR;
    SYSTEM_OBJECT **Link = NULL_PTR;

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"Destroy: object is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemObjectFind(u"Destroy", Object, &Entry);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (SystemObjectStateLive == Entry->State)
    {
        LOG_ERROR(u"Destroy: object %u is live, it has to be closed first", Object->Value);
        Status = E_BUSY;
        goto Cleanup;
    }

    Link = &SystemObjects;
    while ((NULL_PTR != *Link) && (*Link != Entry))
    {
        Link = &(*Link)->Next;
    }

    if (NULL_PTR == *Link)
    {
        LOG_ERROR(u"Destroy: object %u is not on the list", Object->Value);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *Link = Entry->Next;

    FreeStatus = SystemHeapFree(&Entry->Record);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"Destroy: freeing the record failed with status %x", FreeStatus);
        if (E_OK == Status)
        {
            Status = FreeStatus;
        }
    }

    FreeStatus = SystemSlabFree(SystemObjectEntryRecordCache, (VOID **)&Entry);
    if (E_OK != FreeStatus)
    {
        LOG_ERROR(u"Destroy: freeing the entry failed with status %x", FreeStatus);
        if (E_OK == Status)
        {
            Status = FreeStatus;
        }
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemObjectFind(IN CONST CHAR16 *FunctionName, IN CONST OBJECT_ID *Object, OUT SYSTEM_OBJECT **Entry)
{
    STATUS Status = E_OK;
    SYSTEM_OBJECT *CurrentEntry = NULL_PTR;

    if ((NULL_PTR == FunctionName) || (NULL_PTR == Entry))
    {
        LOG_ERROR(u"Find: function name or entry output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Entry)
    {
        LOG_ERROR(u"Find: entry output is not NULL on entry: %x", (UINT64)*Entry);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemObjectEntryRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Object)
    {
        LOG_ERROR(u"%s: object is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if ((0 == Object->Value) || (Object->Value > SystemObjectLastId))
    {
        LOG_ERROR(u"%s: object %u was never given out", FunctionName, Object->Value);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    CurrentEntry = SystemObjects;
    while ((NULL_PTR != CurrentEntry) && (CurrentEntry->Id.Value != Object->Value))
    {
        CurrentEntry = CurrentEntry->Next;
    }

    if (NULL_PTR == CurrentEntry)
    {
        LOG_ERROR(u"%s: object %u is closed", FunctionName, Object->Value);
        Status = E_OBJECT_STALE;
        goto Cleanup;
    }

    *Entry = CurrentEntry;

Cleanup:
    return Status;
}
