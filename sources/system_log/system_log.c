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

#include "system_log.h"
#include "console_controller.h"
#include "system_physical_memory.h"

#define OUTPUT_TYPE_MARKER (u'%')
#define INT64_TYPE (u'd')
#define UINT64_TYPE (u'u')
#define HEX_TYPE (u'x')
#define STRING_TYPE (u's')

#define DEFAULT_TEXT_COLOR 0x00FFFFFF
#define DEBUGG_TEXT_COLOR 0x00FFFFFF
#define INFO_TEXT_COLOR 0x0000FF00
#define WARNING_TEXT_COLOR 0x0000FFFF
#define ERROR_TEXT_COLOR 0x00FF0000

#define MAXIMUM_LOG_CONSUMERS 0x10U

#define LOG_LINE_LENGTH 1024

/* Room past the last full character for one 64-bit number, the newline and the terminator */
#define LOG_LINE_RESERVE 23

static LOG_CONSUMER LogConsumers[MAXIMUM_LOG_CONSUMERS];
static UINT8 NumberOfConsumers = 0;

typedef struct _LOG_VALUES
{
    BOOLEAN IsFromDriver;
    __builtin_va_list KernelValues;
    __builtin_ms_va_list DriverValues;
} LOG_VALUES;

static CHAR16 *AddInt(IN OUT CHAR16 *Output, IN INT64 Value);
static CHAR16 *AddUint(IN OUT CHAR16 *Output, IN UINT64 Value);
static CHAR16 *AddHex(IN OUT CHAR16 *Output, IN UINT64 Value);
static CHAR16 *AddString(IN OUT CHAR16 *Output, IN CHAR16 *End, IN CONST CHAR16 *String);
static UINT64 GetNextValue(IN OUT LOG_VALUES *Values);
static CHAR16 *AddFormat(IN OUT CHAR16 *Output, IN CHAR16 *End, IN CONST CHAR16 *Format, IN OUT LOG_VALUES *Values);
static VOID WriteLine(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, IN OUT LOG_VALUES *Values);

VOID LogInit(VOID)
{
    NumberOfConsumers = 0;
    for (UINT64 Index = 0; Index < MAXIMUM_LOG_CONSUMERS; Index ++)
    {
        LogConsumers[Index] = NULL_PTR;
    }
}

VOID LogDebug(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...)
{
    LOG_VALUES Values;

    Values.IsFromDriver = FALSE;
    __builtin_va_start(Values.KernelValues, Format);
    WriteLine(ModuleTag, Format, &Values);
    __builtin_va_end(Values.KernelValues);
}

VOID LogInfo(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...)
{
    LOG_VALUES Values;

    Values.IsFromDriver = FALSE;
    __builtin_va_start(Values.KernelValues, Format);
    WriteLine(ModuleTag, Format, &Values);
    __builtin_va_end(Values.KernelValues);
}

VOID LogWarning(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...)
{
    LOG_VALUES Values;

    Values.IsFromDriver = FALSE;
    __builtin_va_start(Values.KernelValues, Format);
    WriteLine(ModuleTag, Format, &Values);
    __builtin_va_end(Values.KernelValues);
}

VOID LogError(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...)
{
    LOG_VALUES Values;

    Values.IsFromDriver = FALSE;
    __builtin_va_start(Values.KernelValues, Format);
    WriteLine(ModuleTag, Format, &Values);
    __builtin_va_end(Values.KernelValues);
}

STATUS API LogWriteDriverLine(IN UINT32 Level, IN CONST CHAR16 *DriverName, IN CONST CHAR16 *Format, IN __builtin_ms_va_list Values)
{
    STATUS Status = E_OK;
    LOG_VALUES DriverValues;

    if ((Level > LOG_LEVEL_ERROR) || (NULL_PTR == DriverName) || (NULL_PTR == Format))
    {
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    DriverValues.IsFromDriver = TRUE;
    DriverValues.DriverValues = Values;
    WriteLine(DriverName, Format, &DriverValues);

Cleanup:
    return Status;
}

VOID LogRegisterConsumer(CONST LOG_CONSUMER LogConsumer)
{
    LogConsumers[NumberOfConsumers] = LogConsumer;
    NumberOfConsumers ++;
}

static CHAR16 *AddInt(IN OUT CHAR16 *Output, IN INT64 Value)
{
    UINT64 Magnitude = (UINT64)Value;

    if (Value < 0)
    {
        Output[0] = u'-';
        Output++;
        Magnitude = 0 - Magnitude;
    }

    return AddUint(Output, Magnitude);
}

static CHAR16 *AddUint(IN OUT CHAR16 *Output, IN UINT64 Value)
{
    UINT64 Lenght = 0;

    do
    {
        Output[Lenght++] = u'0' + (Value % 10);
        Value /= 10;
    } while (Value > 0);

    for (UINT64 i = 0; i < Lenght / 2; ++i)
    {
        CHAR16 Charater = Output[i];
        Output[i] = Output[Lenght - i - 1];
        Output[Lenght - i - 1] = Charater;
    }

    return Output + Lenght;
}

static CHAR16 *AddHex(IN OUT CHAR16 *Output, IN UINT64 Value)
{
    UINT64 Lenght = 0;
    CHAR16 Charater = 0;

    do
    {
        if (Value % 16 < 10)
        {
            Charater = u'0' + (Value % 16);
        }
        else
        {
            Charater = u'A' - 10 + (Value % 16);
        }
        Output[Lenght++] = Charater;
        Value /= 16;
    } while (Value > 0);

    for (UINT64 i = 0; i < Lenght / 2; ++i)
    {
        Charater = Output[i];
        Output[i] = Output[Lenght - i - 1];
        Output[Lenght - i - 1] = Charater;
    }

    return Output + Lenght;
}
static CHAR16 *AddString(IN OUT CHAR16 *Output, IN CHAR16 *End, IN CONST CHAR16 *String)
{
    if (NULL_PTR == String)
    {
        String = u"(null)";
    }

    for (UINT64 i = 0; (u'\0' != String[i]) && (Output < End); ++i)
    {
        Output[0] = String[i];
        Output++;
    }

    return Output;
}

static UINT64 GetNextValue(IN OUT LOG_VALUES *Values)
{
    UINT64 Value = 0;

    if (TRUE == Values->IsFromDriver)
    {
        Value = __builtin_va_arg(Values->DriverValues, UINT64);
    }
    else
    {
        Value = __builtin_va_arg(Values->KernelValues, UINT64);
    }

    return Value;
}

static CHAR16 *AddFormat(IN OUT CHAR16 *Output, IN CHAR16 *End, IN CONST CHAR16 *Format, IN OUT LOG_VALUES *Values)
{
    BOOLEAN OutputTypeMarker = FALSE;

    for (UINT64 i = 0; (u'\0' != Format[i]) && (Output < End); ++i)
    {
        if (FALSE == OutputTypeMarker)
        {
            if (OUTPUT_TYPE_MARKER == Format[i])
            {
                OutputTypeMarker = TRUE;
            }
            else
            {
                Output[0] = Format[i];
                Output++;
            }
        }
        else
        {
            switch (Format[i])
            {
            case INT64_TYPE:
                Output = AddInt(Output, (INT64)GetNextValue(Values));
                break;

            case UINT64_TYPE:
                Output = AddUint(Output, GetNextValue(Values));
                break;

            case HEX_TYPE:
                Output = AddHex(Output, GetNextValue(Values));
                break;

            case STRING_TYPE:
                Output = AddString(Output, End, (CONST CHAR16 *)GetNextValue(Values));
                break;
            default:
                Output[0] = u'%';
                Output++;
                break;
            }
            OutputTypeMarker = FALSE;
        }
    }

    return Output;
}

static VOID WriteLine(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, IN OUT LOG_VALUES *Values)
{
    CHAR16 Line[LOG_LINE_LENGTH];
    CHAR16 *End = &Line[LOG_LINE_LENGTH - LOG_LINE_RESERVE];
    CHAR16 *Output = Line;

    Output = AddString(Output, End, ModuleTag);
    Output = AddString(Output, End, u": ");
    Output = AddFormat(Output, End, Format, Values);
    Output[0] = u'\n';
    Output[1] = u'\0';

    for (UINT64 Index = 0; Index < NumberOfConsumers; Index ++)
    {
        LogConsumers[Index](Line, DEBUGG_TEXT_COLOR);
    }
}
