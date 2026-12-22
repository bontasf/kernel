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

#include "exception_handler.h"

#include "interrupt_descriptor_table.h"
#include "system_log.h"

/***************************************************************************************************
 *  DEFINES
 **************************************************************************************************/

#define MODULE_TAG u"EXCEPTION_HANDLER"

#define EXCEPTION_HANDLER_DIVIDE_ERROR_VECTOR           0
#define EXCEPTION_HANDLER_INVALID_OPCODE_VECTOR         6
#define EXCEPTION_HANDLER_DOUBLE_FAULT_VECTOR           8
#define EXCEPTION_HANDLER_GENERAL_PROTECTION_VECTOR     13
#define EXCEPTION_HANDLER_PAGE_FAULT_VECTOR             14

/* Page fault error code bits */
#define EXCEPTION_HANDLER_PAGE_FAULT_PRESENT            (1ULL << 0)
#define EXCEPTION_HANDLER_PAGE_FAULT_WRITE              (1ULL << 1)
#define EXCEPTION_HANDLER_PAGE_FAULT_USER_MODE          (1ULL << 2)
#define EXCEPTION_HANDLER_PAGE_FAULT_RESERVED_BIT       (1ULL << 3)
#define EXCEPTION_HANDLER_PAGE_FAULT_INSTRUCTION_FETCH  (1ULL << 4)

/***************************************************************************************************
 *  LOCAL FUNCTION DECLARATIONS
 **************************************************************************************************/

static VOID INTERRUPT ExceptionHandlerDivideError(INTERRUPT_FRAME *InterruptFrame);

static VOID INTERRUPT ExceptionHandlerInvalidOpcode(INTERRUPT_FRAME *InterruptFrame);

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerDoubleFault(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode);

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerGeneralProtection(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode);

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerPageFault(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode);

static VOID ExceptionHandlerLogFrame(IN CONST INTERRUPT_FRAME *InterruptFrame);

static VOID NORETURN ExceptionHandlerHalt(VOID);

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API ExceptionHandlerInit(VOID)
{
    STATUS Status = E_OK;

    Status = InterruptDescriptorTableSetISR(EXCEPTION_HANDLER_DIVIDE_ERROR_VECTOR, (UINT64)ExceptionHandlerDivideError, TYPE_ATTRIBUTES_TRAP);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = InterruptDescriptorTableSetISR(EXCEPTION_HANDLER_INVALID_OPCODE_VECTOR, (UINT64)ExceptionHandlerInvalidOpcode, TYPE_ATTRIBUTES_TRAP);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = InterruptDescriptorTableSetISR(EXCEPTION_HANDLER_DOUBLE_FAULT_VECTOR, (UINT64)ExceptionHandlerDoubleFault, TYPE_ATTRIBUTES_TRAP);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = InterruptDescriptorTableSetISR(EXCEPTION_HANDLER_GENERAL_PROTECTION_VECTOR, (UINT64)ExceptionHandlerGeneralProtection, TYPE_ATTRIBUTES_TRAP);
    if (E_OK != Status)
    {
        goto Cleanup;
    }

    Status = InterruptDescriptorTableSetISR(EXCEPTION_HANDLER_PAGE_FAULT_VECTOR, (UINT64)ExceptionHandlerPageFault, TYPE_ATTRIBUTES_TRAP);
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

static VOID INTERRUPT ExceptionHandlerDivideError(INTERRUPT_FRAME *InterruptFrame)
{
    LOG_ERROR(u"Divide error");
    ExceptionHandlerLogFrame(InterruptFrame);
    ExceptionHandlerHalt();
}

static VOID INTERRUPT ExceptionHandlerInvalidOpcode(INTERRUPT_FRAME *InterruptFrame)
{
    LOG_ERROR(u"Invalid opcode");
    ExceptionHandlerLogFrame(InterruptFrame);
    ExceptionHandlerHalt();
}

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerDoubleFault(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode)
{
    LOG_ERROR(u"Double fault, error code: %x", ErrorCode);
    ExceptionHandlerLogFrame(InterruptFrame);
    ExceptionHandlerHalt();
}

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerGeneralProtection(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode)
{
    LOG_ERROR(u"General protection fault, error code: %x", ErrorCode);
    ExceptionHandlerLogFrame(InterruptFrame);
    ExceptionHandlerHalt();
}

static VOID INTERRUPT REALIGN_STACK ExceptionHandlerPageFault(INTERRUPT_FRAME *InterruptFrame, UINT64 ErrorCode)
{
    VIRTUAL_ADDRESS FaultAddress = 0;

    ASM("mov %%cr2, %0" : "=r"(FaultAddress));

    LOG_ERROR(u"Page fault at address: %x, error code: %x", FaultAddress, ErrorCode);

    if (0 != (ErrorCode & EXCEPTION_HANDLER_PAGE_FAULT_PRESENT))
    {
        LOG_ERROR(u"Cause: rights violation on a present page");
    }
    else
    {
        LOG_ERROR(u"Cause: page not present");
    }

    if (0 != (ErrorCode & EXCEPTION_HANDLER_PAGE_FAULT_INSTRUCTION_FETCH))
    {
        LOG_ERROR(u"Access: instruction fetch");
    }
    else if (0 != (ErrorCode & EXCEPTION_HANDLER_PAGE_FAULT_WRITE))
    {
        LOG_ERROR(u"Access: write");
    }
    else
    {
        LOG_ERROR(u"Access: read");
    }

    if (0 != (ErrorCode & EXCEPTION_HANDLER_PAGE_FAULT_USER_MODE))
    {
        LOG_ERROR(u"Mode: user");
    }
    else
    {
        LOG_ERROR(u"Mode: kernel");
    }

    if (0 != (ErrorCode & EXCEPTION_HANDLER_PAGE_FAULT_RESERVED_BIT))
    {
        LOG_ERROR(u"A page table entry has a reserved bit set");
    }

    ExceptionHandlerLogFrame(InterruptFrame);
    ExceptionHandlerHalt();
}

static VOID ExceptionHandlerLogFrame(IN CONST INTERRUPT_FRAME *InterruptFrame)
{
    LOG_ERROR(u"RIP: %x", InterruptFrame->Rip);
    LOG_ERROR(u"CS: %x", InterruptFrame->Cs);
    LOG_ERROR(u"RFLAGS: %x", InterruptFrame->RFlags);
    LOG_ERROR(u"RSP: %x", InterruptFrame->RSP);
    LOG_ERROR(u"SS: %x", InterruptFrame->SS);
}

static VOID NORETURN ExceptionHandlerHalt(VOID)
{
    ASM(
        "cli\n\t"
        "1:\n\t"
        "hlt\n\t"
        "jmp 1b\n\t"
    );
    __builtin_unreachable();
}
