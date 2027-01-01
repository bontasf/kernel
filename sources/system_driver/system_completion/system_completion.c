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

#include "system_completion.h"

#include "status.h"
#include "utils.h"
#include "system_slab.h"
#include "system_time.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_COMPLETION"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_COMPLETION
{
    SYSTEM_COMPLETION *Next;
    UINT64 Tag;

    /* Not a pointer: the instance may end before the completion is retired */
    DRIVER_CONTEXT OwnerContext;

    BOOLEAN IsPosted;
    STATUS Result;
} SYSTEM_COMPLETION;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static SYSTEM_SLAB_CACHE *SystemCompletionRecordCache = NULL_PTR;

static SYSTEM_COMPLETION *SystemCompletions = NULL_PTR;

/* Tag 0 does not exist */
static UINT64 SystemCompletionLastTag = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemCompletionCheckCompletion(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_COMPLETION *Completion);

static STATUS API SystemCompletionPollOwner(IN SYSTEM_DRIVER_INSTANCE *Owner);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemCompletionInit(VOID)
{
    STATUS Status = E_OK;
    SYSTEM_SLAB_ARENA *KernelArena = NULL_PTR;

    if (NULL_PTR != SystemCompletionRecordCache)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = SystemSlabGetKernelArena(&KernelArena);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: getting the kernel arena failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabCacheCreate(&SystemCompletionRecordCache, KernelArena, u"COMP", sizeof(SYSTEM_COMPLETION));
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: creating the completion record cache failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

STATUS API SystemCompletionCreate(OUT SYSTEM_COMPLETION **Completion, OUT UINT64 *Tag, IN CONST SYSTEM_DRIVER_INSTANCE *Owner)
{
    STATUS Status = E_OK;
    SYSTEM_COMPLETION *NewCompletion = NULL_PTR;
    DRIVER_CONTEXT OwnerContext;

    if (NULL_PTR == SystemCompletionRecordCache)
    {
        LOG_ERROR(u"Create: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if ((NULL_PTR == Completion) || (NULL_PTR == Tag))
    {
        LOG_ERROR(u"Create: completion or tag output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR != *Completion)
    {
        LOG_ERROR(u"Create: completion output is not NULL on entry: %x", (UINT64)*Completion);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == Owner)
    {
        LOG_ERROR(u"Create: owner is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    MemorySet(&OwnerContext, 0, sizeof(OwnerContext));
    Status = SystemDriverInstanceGetInformation(Owner, &OwnerContext, NULL_PTR, NULL_PTR, NULL_PTR);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: reading the owner's context failed with status %x", Status);
        goto Cleanup;
    }

    Status = SystemSlabAllocate(SystemCompletionRecordCache, (VOID **)&NewCompletion);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Create: allocating the completion record failed with status %x", Status);
        goto Cleanup;
    }

    SystemCompletionLastTag = SystemCompletionLastTag + 1;

    NewCompletion->Tag = SystemCompletionLastTag;
    MemoryCopy(&NewCompletion->OwnerContext, &OwnerContext, sizeof(NewCompletion->OwnerContext));
    NewCompletion->IsPosted = FALSE;

    NewCompletion->Next = SystemCompletions;
    SystemCompletions = NewCompletion;

    *Completion = NewCompletion;
    *Tag = NewCompletion->Tag;

Cleanup:
    return Status;
}

STATUS API SystemCompletionPost(IN CONST DRIVER_CONTEXT *Poster, IN UINT64 Tag, IN STATUS Result)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *PosterInstance = NULL_PTR;
    SYSTEM_COMPLETION *CurrentCompletion= NULL_PTR;
    SYSTEM_COMPLETION *FoundCompletion = NULL_PTR;

    if (NULL_PTR == SystemCompletionRecordCache)
    {
        LOG_ERROR(u"Post: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Poster)
    {
        LOG_ERROR(u"Post: context is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceFromContext(&PosterInstance, Poster);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Post: context %x may not post tag %u, status %x", Poster->Value, Tag, Status);
        goto Cleanup;
    }

    CurrentCompletion= SystemCompletions;
    while ((NULL_PTR != CurrentCompletion) && (NULL_PTR == FoundCompletion))
    {
        if (Tag == CurrentCompletion->Tag)
        {
            FoundCompletion = CurrentCompletion;
        }
        CurrentCompletion= CurrentCompletion->Next;
    }

    if (NULL_PTR == FoundCompletion)
    {
        LOG_ERROR(u"Post: context %x posted tag %u, which is not outstanding", Poster->Value, Tag);
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    if (Poster->Value != FoundCompletion->OwnerContext.Value)
    {
        LOG_ERROR(u"Post: context %x posted tag %u, which belongs to context %x", Poster->Value, Tag, FoundCompletion->OwnerContext.Value);
        Status = E_ACCESS_DENIED;
        goto Cleanup;
    }

    if (TRUE == FoundCompletion->IsPosted)
    {
        LOG_ERROR(u"Post: context %x posted tag %u twice, first %x, now %x", Poster->Value, Tag, FoundCompletion->Result, Result);
        Status = E_BUSY;
        goto Cleanup;
    }

    FoundCompletion->Result = Result;
    FoundCompletion->IsPosted = TRUE;

Cleanup:
    return Status;
}

STATUS API SystemCompletionWait(IN SYSTEM_COMPLETION *Completion, OUT STATUS *Result, IN UINT64 DeadlineNanoseconds)
{
    STATUS Status = E_OK;
    SYSTEM_DRIVER_INSTANCE *Owner = NULL_PTR;
    UINT64 Nanoseconds = 0;

    if (NULL_PTR == Completion)
    {
        LOG_ERROR(u"Wait: completion is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemCompletionCheckCompletion(u"Wait", Completion);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    if (NULL_PTR == Result)
    {
        LOG_ERROR(u"Wait: result output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceFromContext(&Owner, &Completion->OwnerContext);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Wait: the owner of tag %u is gone, context %x, status %x", Completion->Tag, Completion->OwnerContext.Value, Status);
        goto Cleanup;
    }

    while (FALSE == Completion->IsPosted)
    {
        Status = SystemCompletionPollOwner(Owner);
        if (E_OK != Status)
        {
            LOG_ERROR(u"Wait: polling the owner of tag %u failed with status %x", Completion->Tag, Status);
            goto Cleanup;
        }
        if (FALSE == Completion->IsPosted)
        {
            Status = SystemTimeGetNanoseconds(&Nanoseconds);
            if (E_OK != Status)
            {
                LOG_ERROR(u"Wait: reading the clock failed with status %x", Status);
                goto Cleanup;
            }

            if (Nanoseconds >= DeadlineNanoseconds)
            {
                LOG_ERROR(u"Wait: context %x did not post tag %u in time", Completion->OwnerContext.Value, Completion->Tag);
                Status = E_TIMED_OUT;
                goto Cleanup;
            }
        }
    }

    *Result = Completion->Result;

Cleanup:
    return Status;
}

STATUS API SystemCompletionRetire(IN OUT SYSTEM_COMPLETION **Completion)
{
    STATUS Status = E_OK;
    SYSTEM_COMPLETION **Link = NULL_PTR;

    if (NULL_PTR == Completion)
    {
        LOG_ERROR(u"Retire: completion pointer is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == *Completion)
    {
        LOG_ERROR(u"Retire: completion is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemCompletionCheckCompletion(u"Retire", *Completion);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Link = &SystemCompletions;
    while ((NULL_PTR != *Link) && (*Link != *Completion))
    {
        Link = &(*Link)->Next;
    }

    if (NULL_PTR == *Link)
    {
        LOG_ERROR(u"Retire: completion %x is not on the list", (UINT64)*Completion);
        Status = E_NOT_OK;
        goto Cleanup;
    }

    *Link = (*Completion)->Next;
    Status = SystemSlabFree(SystemCompletionRecordCache, (VOID **)Completion);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Retire: freeing the completion record failed with status %x", Status);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemCompletionCheckCompletion(IN CONST CHAR16 *FunctionName, IN CONST SYSTEM_COMPLETION *Completion)
{
    STATUS Status = E_OK;

    if (NULL_PTR == FunctionName)
    {
        LOG_ERROR(u"CheckCompletion: function name is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (NULL_PTR == SystemCompletionRecordCache)
    {
        LOG_ERROR(u"%s: not initialized", FunctionName);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Completion)
    {
        LOG_ERROR(u"%s: completion is NULL", FunctionName);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemSlabCheckObject(SystemCompletionRecordCache, Completion);
    if (E_OK != Status)
    {
        LOG_ERROR(u"%s: %x is not a live completion", FunctionName, (UINT64)Completion);
        goto Cleanup;
    }

Cleanup:
    return Status;
}

static STATUS API SystemCompletionPollOwner(IN SYSTEM_DRIVER_INSTANCE *Owner)
{
    STATUS Status = E_OK;
    STATUS LeaveStatus = E_OK;
    BOOLEAN IsEntered = FALSE;
    VOID *Self = NULL_PTR;
    CONST DRIVER_HEADER *Driver = NULL_PTR;

    if (NULL_PTR == Owner)
    {
        LOG_ERROR(u"PollOwner: owner is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemDriverInstanceEnter(Owner, SystemDriverVerbHandleInterrupt, &Self, &Driver);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PollOwner: entering instance %x failed with status %x", (UINT64)Owner, Status);
        goto Cleanup;
    }

    IsEntered = TRUE;

    if (NULL_PTR == Driver->HandleInterrupt)
    {
        LOG_ERROR(u"PollOwner: %s has no HandleInterrupt", Driver->Name);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    Status = Driver->HandleInterrupt(Self, InterruptFull);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PollOwner: HandleInterrupt of %s failed with status %x", Driver->Name, Status);
        Status = E_DRIVER_FAULT;
        goto Cleanup;
    }

Cleanup:
    if (TRUE == IsEntered)
    {
        LeaveStatus = SystemDriverInstanceLeave(Owner);
        if (E_OK != LeaveStatus)
        {
            LOG_ERROR(u"PollOwner: leaving instance %x failed with status %x", (UINT64)Owner, LeaveStatus);
            if (E_OK == Status)
            {
                Status = LeaveStatus;
            }
        }
    }

    return Status;
}
