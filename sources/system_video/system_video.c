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

#include "system_video.h"

#include "system_heap.h"
#include "utils.h"

typedef struct _SYSTEM_VIDEO
{
    UINT32 Version;
    UINT32 HorizontalResolution;
    UINT32 VerticalResolution;
    UINT8 PixelFormat;
    UINT32 RedMask;
    UINT32 GreenMask;
    UINT32 BlueMask;
    UINT32 ReservedMask;
    UINT32 PixelsPerScanLine;
    UINT64 FrameBufferBase;
    UINT64 FrameBufferSize;
} SYSTEM_VIDEO;

static SYSTEM_VIDEO SystemVideo;
static UINT64 NumberOfApplications;
static UINT64 ApplicationCapacity;
static CONST APPLICATION_VIEW **Applications;
static BOOLEAN IsInitialized = FALSE;

static STATUS API SystemVideoDrawApplicationViewInfo(IN CONST APPLICATION_VIEW_INFO *View);

STATUS API SystemVideoInit(IN CONST VIDEO_ADAPTER *VideoAdapter)
{
    STATUS Status = E_OK;
    UINT32 *FrameBuffer = NULL_PTR;

    if (NULL_PTR == VideoAdapter)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (TRUE == IsInitialized)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    SystemVideo.Version = VideoAdapter->Info.Version;
    SystemVideo.HorizontalResolution = VideoAdapter->Info.HorizontalResolution;
    SystemVideo.VerticalResolution = VideoAdapter->Info.VerticalResolution;
    SystemVideo.PixelFormat = VideoAdapter->Info.PixelFormat;
    SystemVideo.RedMask = VideoAdapter->Info.PixelInformation.RedMask;
    SystemVideo.GreenMask = VideoAdapter->Info.PixelInformation.GreenMask;
    SystemVideo.BlueMask = VideoAdapter->Info.PixelInformation.BlueMask;
    SystemVideo.ReservedMask = VideoAdapter->Info.PixelInformation.ReservedMask;
    SystemVideo.PixelsPerScanLine = VideoAdapter->Info.PixelsPerScanLine;
    SystemVideo.FrameBufferBase = VideoAdapter->FrameBufferBase;
    SystemVideo.FrameBufferSize = VideoAdapter->FrameBufferSize;

    FrameBuffer = (UINT32 *)SystemVideo.FrameBufferBase;
    for (UINT64 i = 0; i < SystemVideo.PixelsPerScanLine * SystemVideo.VerticalResolution; ++i)
    {
        FrameBuffer[i] = 0x0000FF00;
    }

    NumberOfApplications = 0;
    ApplicationCapacity = 0;
    Applications = NULL_PTR;
    IsInitialized = TRUE;

Cleanup:
    if (E_OK != Status)
    {
        SystemVideo.Version = 0;
        SystemVideo.VerticalResolution = 0;
        SystemVideo.PixelFormat = 0;
        SystemVideo.RedMask = 0;
        SystemVideo.GreenMask = 0;
        SystemVideo.BlueMask = 0;
        SystemVideo.ReservedMask = 0;
        SystemVideo.PixelsPerScanLine = 0;
        SystemVideo.FrameBufferBase = 0;
        SystemVideo.FrameBufferSize = 0;
    }

    return Status;
}

STATUS API SystemVideoRegisterApplicationView(IN CONST APPLICATION_VIEW *ApplicationView)
{
    STATUS Status = E_OK;
    CONST APPLICATION_VIEW **NewApplications = NULL_PTR;
    VOID *OldApplications = NULL_PTR;
    UINT64 NewCapacity = 0;

    if (FALSE == IsInitialized)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR == ApplicationView)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    /* The list of views grows by doubling, so there is no fixed number of views */
    if (NumberOfApplications == ApplicationCapacity)
    {
        NewCapacity = ApplicationCapacity * 2;
        if (0 == NewCapacity)
        {
            NewCapacity = 1;
        }

        Status = SystemHeapAllocate((VOID **)&NewApplications, NewCapacity * sizeof(*Applications));
        if (E_OK != Status)
        {
            goto Cleanup;
        }

        if (0 != NumberOfApplications)
        {
            MemoryCopy(Applications, NewApplications, NumberOfApplications * sizeof(*Applications));
            OldApplications = (VOID *)Applications;
            (VOID) SystemHeapFree(&OldApplications);
        }

        Applications = NewApplications;
        ApplicationCapacity = NewCapacity;
    }

    Applications[NumberOfApplications] = ApplicationView;
    NumberOfApplications = NumberOfApplications + 1;

Cleanup:
    return Status;
}

STATUS API SystemVideoRedraw(VOID)
{
    STATUS Status = E_OK;

    if (FALSE == IsInitialized)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 i = 0; i < NumberOfApplications; ++i)
    {
        if (E_OK != SystemVideoDrawApplicationViewInfo(Applications[i]->Info))
        {
            Status = E_NOT_OK;
        }
    }

Cleanup:
    return Status;
}

static STATUS API SystemVideoDrawApplicationViewInfo(IN CONST APPLICATION_VIEW_INFO *View)
{
    STATUS Status = E_OK;
    UINT32 *FrameBuffer = NULL_PTR;
    UINT64 DisplaysXy = 0;
    UINT64 ViewPixelBufferIndex = 0;

    if (View->PositionY + View->Height > SystemVideo.VerticalResolution)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (View->PositionX + View->Width > SystemVideo.HorizontalResolution)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    FrameBuffer = (UINT32 *)SystemVideo.FrameBufferBase;
    if (NULL_PTR == FrameBuffer)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    DisplaysXy = View->PositionY * SystemVideo.PixelsPerScanLine + View->PositionX;
    for (UINT64 i = 0; i < View->Height; ++i)
    {
        for (UINT64 j = 0; j < View->Width; ++j)
        {
            FrameBuffer[DisplaysXy + j] = View->FrameBuffer[ViewPixelBufferIndex++];
        }
        DisplaysXy += SystemVideo.PixelsPerScanLine;
    }

Cleanup:
    return Status;
}
