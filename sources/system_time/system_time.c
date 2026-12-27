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

#include "system_time.h"

#include "status.h"
#include "system_log.h"
#include "system_device_memory.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"SYSTEM_TIME"

/* The sizes, bits and the longest tick (100 nanoseconds) come from the HPET specification 1.0a */
#define HPET_REGISTER_BYTE_COUNT                (1024)
#define HPET_TIMER_REGISTERS_OFFSET             (0x100)
#define HPET_LONGEST_TICK_FEMTOSECONDS          (100000000)
#define HPET_CAPABILITY_COUNTER_IS_64_BIT       (1U << 13)
#define HPET_CONFIGURATION_ENABLE               (1U << 0)
#define HPET_CONFIGURATION_LEGACY_ROUTING       (1U << 1)

#define FEMTOSECONDS_PER_NANOSECOND             (1000000ULL)

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _HPET_TIMER_REGISTERS
{
    UINT32 Configuration;
    UINT32 InterruptRouteCapabilities;
    UINT32 ComparatorLow;
    UINT32 ComparatorHigh;
    UINT32 InterruptMessageData;
    UINT32 InterruptMessageAddress;
    UINT32 Reserved[2];
} HPET_TIMER_REGISTERS;

/* Every register is read and written as 32 bits, a 64-bit read may arrive in two halves */
typedef struct _HPET_REGISTERS
{
    UINT32 Capabilities;
    UINT32 TickFemtoseconds;
    UINT32 Reserved0[2];
    UINT32 Configuration;
    UINT32 Reserved1[3];
    UINT32 InterruptStatus;
    UINT32 Reserved2[51];
    UINT32 CounterLow;
    UINT32 CounterHigh;
    UINT32 Reserved3[2];

    /* As many as fit, bits 8 to 12 of Capabilities hold the index of the last one that exists */
    HPET_TIMER_REGISTERS Timers[(HPET_REGISTER_BYTE_COUNT - HPET_TIMER_REGISTERS_OFFSET) / sizeof(HPET_TIMER_REGISTERS)];
} HPET_REGISTERS;

/***************************************************************************************************
 *  LOCAL VARIABLES
 **************************************************************************************************/

static volatile HPET_REGISTERS *SystemTimeRegisters = NULL_PTR;

static UINT64 SystemTimeTickFemtoseconds = 0;

static BOOLEAN SystemTimeIsCounter64Bit = FALSE;

/* Only a 32-bit counter needs these: the last value read, and how often it started again at 0 */
static UINT32 SystemTimeLastCounterLow = 0;
static UINT64 SystemTimeCounterTurns = 0;

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static STATUS API SystemTimeReadTicks(OUT UINT64 *Ticks);

static STATUS API SystemTimeTicksToNanoseconds(IN UINT64 Ticks, OUT UINT64 *Nanoseconds);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemTimeInit(IN PHYSICAL_ADDRESS HpetBaseAddress)
{
    STATUS Status = E_OK;
    VIRTUAL_ADDRESS VirtualAddress = 0;

    if (NULL_PTR != SystemTimeRegisters)
    {
        LOG_ERROR(u"Init: already initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (0 == HpetBaseAddress)
    {
        LOG_ERROR(u"Init: the firmware describes no HPET");
        Status = E_NOT_FOUND;
        goto Cleanup;
    }

    Status = SystemDeviceMemoryMap(&VirtualAddress, HpetBaseAddress, HPET_REGISTER_BYTE_COUNT, MemoryCacheUncacheable);
    if (E_OK != Status)
    {
        LOG_ERROR(u"Init: mapping the registers at %x failed with status %x", HpetBaseAddress, Status);
        goto Cleanup;
    }

    SystemTimeRegisters = (HPET_REGISTERS *) VirtualAddress;
    if ((0 == SystemTimeRegisters->TickFemtoseconds) || (SystemTimeRegisters->TickFemtoseconds > HPET_LONGEST_TICK_FEMTOSECONDS))
    {
        LOG_ERROR(u"Init: a tick of %u femtoseconds is not allowed", (UINT64)SystemTimeRegisters->TickFemtoseconds);
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    SystemTimeTickFemtoseconds = SystemTimeRegisters->TickFemtoseconds;
    SystemTimeIsCounter64Bit = (0 != (SystemTimeRegisters->Capabilities & HPET_CAPABILITY_COUNTER_IS_64_BIT));

    SystemTimeRegisters->Configuration &= ~HPET_CONFIGURATION_ENABLE;
    SystemTimeRegisters->Configuration &= ~HPET_CONFIGURATION_LEGACY_ROUTING;
    SystemTimeRegisters->CounterLow = 0;
    SystemTimeRegisters->CounterHigh = 0;
    SystemTimeRegisters->Configuration |= HPET_CONFIGURATION_ENABLE;

    LOG_INFO(u"Clock started: HPET at %x, %u femtoseconds a tick, 64-bit counter: %u", HpetBaseAddress, SystemTimeTickFemtoseconds, (UINT64)SystemTimeIsCounter64Bit);

Cleanup:
    if (E_OK != Status)
    {
        if (0 != VirtualAddress)
        {
            SystemTimeRegisters = NULL_PTR;
            (VOID) SystemDeviceMemoryUnmap(&VirtualAddress);
        }
    }

    return Status;
}

STATUS API SystemTimeGetNanoseconds(OUT UINT64 *Nanoseconds)
{
    STATUS Status = E_OK;
    UINT64 Ticks = 0;

    if (NULL_PTR == SystemTimeRegisters)
    {
        LOG_ERROR(u"GetNanoseconds: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Nanoseconds)
    {
        LOG_ERROR(u"GetNanoseconds: output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Status = SystemTimeReadTicks(&Ticks);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = SystemTimeTicksToNanoseconds(Ticks, Nanoseconds);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

Cleanup:
    return Status;
}

/***************************************************************************************************
 *  LOCAL FUNCTIONS
 **************************************************************************************************/

static STATUS API SystemTimeReadTicks(OUT UINT64 *Ticks)
{
    STATUS Status = E_OK;
    UINT32 CounterHigh = 0;
    UINT32 CounterLow = 0;

    if (NULL_PTR == SystemTimeRegisters)
    {
        LOG_ERROR(u"ReadTicks: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Ticks)
    {
        LOG_ERROR(u"ReadTicks: output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    if (TRUE == SystemTimeIsCounter64Bit)
    {
        CounterHigh = SystemTimeRegisters->CounterHigh;
        CounterLow = SystemTimeRegisters->CounterLow;
        while (CounterHigh != SystemTimeRegisters->CounterHigh)
        {
            CounterHigh = SystemTimeRegisters->CounterHigh;
            CounterLow = SystemTimeRegisters->CounterLow;
        }

        *Ticks = ((UINT64)CounterHigh << 32) | CounterLow;
    }
    else
    {
        CounterLow = SystemTimeRegisters->CounterLow;
        if (CounterLow < SystemTimeLastCounterLow)
        {
            SystemTimeCounterTurns = SystemTimeCounterTurns + 1;
        }

        SystemTimeLastCounterLow = CounterLow;
        *Ticks = (SystemTimeCounterTurns << 32) | CounterLow;
    }

Cleanup:
    return Status;
}

static STATUS API SystemTimeTicksToNanoseconds(IN UINT64 Ticks, OUT UINT64 *Nanoseconds)
{
    STATUS Status = E_OK;
    UINT64 WholeParts = 0;
    UINT64 Rest = 0;

    if (NULL_PTR == SystemTimeRegisters)
    {
        LOG_ERROR(u"TicksToNanoseconds: not initialized");
        Status = E_NOT_SUPPORTED;
        goto Cleanup;
    }

    if (NULL_PTR == Nanoseconds)
    {
        LOG_ERROR(u"TicksToNanoseconds: output is NULL");
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    WholeParts = Ticks / FEMTOSECONDS_PER_NANOSECOND;
    Rest = Ticks % FEMTOSECONDS_PER_NANOSECOND;
    *Nanoseconds = WholeParts * SystemTimeTickFemtoseconds + (Rest * SystemTimeTickFemtoseconds) / FEMTOSECONDS_PER_NANOSECOND;

Cleanup:
    return Status;
}
