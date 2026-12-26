/*
 * Copyright (C) 2024 Sebastiano-Florin Bonta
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

#include "console_controller.h"

#include "system_heap.h"
#include "system_fonts.h"

#define DEFAULT_CONSOLE_BACKGROUND_COLOR 0x00000000
#define DEFAULT_CONSOLE_TEXT_COLOR 0x00FFFFFF

#define LETTER_WIDTH 10
#define LETTER_HEIGTH 20

STATUS API ConsoleControllerSetBackgroundColor(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN UINT32 Color);

STATUS API ConsoleControllerSetTextColor(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN UINT32 Color);

STATUS API ConsoleControllerFlush(
    IN CONSOLE_CONTROLLER *ConsoleController);

STATUS API ConsoleControllerPrintText(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN CONST CHAR16 *Text);

STATUS API ConsoleControllerInit(
    IN CONST UINT64 PositionX,
    IN CONST UINT64 PositionY,
    IN CONST UINT64 Width,
    IN CONST UINT64 Heigth,
    OUT CONSOLE_CONTROLLER **ConsoleController)
{
    STATUS Status = E_OK;
    CONSOLE_CONTROLLER *ConsoleControllerOutput = NULL_PTR;

    if (NULL_PTR == ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    if (NULL_PTR != *ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    (VOID) SystemHeapAllocate((VOID **)&ConsoleControllerOutput, sizeof(*ConsoleControllerOutput));
    if (NULL_PTR == ConsoleControllerOutput)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ConsoleControllerOutput->Internal = NULL_PTR;
    (VOID) SystemHeapAllocate((VOID **)&ConsoleControllerOutput->Internal, sizeof(*ConsoleControllerOutput->Internal));
    if (NULL_PTR == ConsoleControllerOutput->Internal)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ConsoleControllerOutput->Internal->ApplicationView = NULL_PTR;
    ApplicationViewInit(PositionX, PositionY, Width, Heigth, &ConsoleControllerOutput->Internal->ApplicationView);
    if (NULL_PTR == ConsoleControllerOutput->Internal->ApplicationView)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ConsoleControllerOutput->Internal->PositionX = 0;
    ConsoleControllerOutput->Internal->PositionY = 0;
    ConsoleControllerOutput->Internal->BackgroundColor = DEFAULT_CONSOLE_BACKGROUND_COLOR;
    ConsoleControllerOutput->Internal->TextColor = DEFAULT_CONSOLE_TEXT_COLOR;
    ConsoleControllerOutput->SetBackgroundColor = ConsoleControllerSetBackgroundColor;
    ConsoleControllerOutput->SetTextColor = ConsoleControllerSetTextColor;
    ConsoleControllerOutput->Flush = ConsoleControllerFlush;
    ConsoleControllerOutput->PrintText = ConsoleControllerPrintText;

Cleanup:
    if ((E_OK != Status) && (NULL_PTR != ConsoleControllerOutput))
    {
        if (NULL_PTR != ConsoleControllerOutput->Internal)
        {
            (VOID) SystemHeapFree((VOID **)&ConsoleControllerOutput->Internal);
        }
        (VOID) SystemHeapFree((VOID **)&ConsoleControllerOutput);
    }

    if (NULL_PTR != ConsoleController)
    {
        *ConsoleController = ConsoleControllerOutput;
    }
    return Status;
}

STATUS API ConsoleControllerSetBackgroundColor(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN UINT32 Color)
{
    STATUS Status = E_OK;
    CONSOLE_CONTROLLER_INTERNAL *Internal = NULL_PTR;

    if (NULL_PTR == ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal = ConsoleController->Internal;
    if (NULL_PTR == Internal)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal->BackgroundColor = Color;

Cleanup:
    return Status;
}

STATUS API ConsoleControllerSetTextColor(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN UINT32 Color)
{
    STATUS Status = E_OK;
    CONSOLE_CONTROLLER_INTERNAL *Internal = NULL_PTR;

    if (NULL_PTR == ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal = ConsoleController->Internal;
    if (NULL_PTR == Internal)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal->TextColor = Color;

Cleanup:
    return Status;
}

STATUS API ConsoleControllerFlush(
    IN CONSOLE_CONTROLLER *ConsoleController)
{
    STATUS Status = E_OK;
    CONSOLE_CONTROLLER_INTERNAL *Internal = NULL_PTR;
    APPLICATION_VIEW *ApplicationView = NULL_PTR;

    if (NULL_PTR == ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal = ConsoleController->Internal;
    if (NULL_PTR == Internal)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ApplicationView = Internal->ApplicationView;
    if (NULL_PTR == ApplicationView)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ApplicationView->FillBackground(ApplicationView, Internal->BackgroundColor);

Cleanup:
    return Status;
}

STATUS API ConsoleControllerPrintText(
    IN CONSOLE_CONTROLLER *ConsoleController,
    IN CONST CHAR16 *Text)
{
    STATUS Status = E_OK;
    CONSOLE_CONTROLLER_INTERNAL *Internal = NULL_PTR;
    APPLICATION_VIEW *ApplicationView = NULL_PTR;
    HII_LETTER_BITMAP *HiiLetterBitmap = NULL_PTR;

    if (NULL_PTR == ConsoleController)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    Internal = ConsoleController->Internal;
    if (NULL_PTR == Internal)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    ApplicationView = Internal->ApplicationView;
    if (NULL_PTR == ApplicationView)
    {
        Status = E_NOT_OK;
        goto Cleanup;
    }

    for (UINT64 i = 0; u'\0' != Text[i]; ++i)
    {
        /* At the right edge the text goes on at the start of the next line */
        if ((u'\n' != Text[i]) && (Internal->PositionX + LETTER_WIDTH > ApplicationView->Info->Width))
        {
            Internal->PositionY += LETTER_HEIGTH;
            Internal->PositionX = 0;
        }

        /* Below the last line the console is cleared and starts again at the top */
        if (Internal->PositionY + LETTER_HEIGTH > ApplicationView->Info->Height)
        {
            Internal->PositionY = 0;
            Internal->PositionX = 0;
            ApplicationView->FillBackground(ApplicationView, Internal->BackgroundColor);
        }

        if (u'\n' != Text[i])
        {
            HiiLetterBitmap = NULL_PTR;
            SystemFontsGetBitmap(Text[i], &HiiLetterBitmap);

            if (NULL_PTR != HiiLetterBitmap)
            {
                ApplicationView->DrawHiiLetterBitmap(ApplicationView,
                                                     Internal->PositionX,
                                                     Internal->PositionY,
                                                     Internal->BackgroundColor,
                                                     Internal->TextColor,
                                                     HiiLetterBitmap);

                Internal->PositionX += LETTER_WIDTH;
            }
        }
        else
        {
            Internal->PositionY += LETTER_HEIGTH;
            Internal->PositionX = 0;
        }
    }

    ApplicationView->NotifyCallback();

Cleanup:
    return Status;
}
