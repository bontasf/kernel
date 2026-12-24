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

#include "kernel_arguments.h"
#include "system_video.h"
#include "system_physical_memory.h"
#include "system_virtual_memory.h"
#include "system_slab.h"
#include "utils.h"
#include "console_controller.h"
#include "system_fonts.h"
#include "system_log.h"

#include "global_descriptor_table.h"
#include "interrupt_descriptor_table.h"
#include "local_apic.h"
#include "io_apic.h"
#include "acpi2_parser.h"
#include "system_configuration_table.h"
#include "system_calls.h"
#include "ps2_controller.h"
#include "keyboard_controller.h"
#include "system_keyboard_scan_codes.h"
#include "pic.h"
#include "port.h"
#include "pcie_controller.h"
#include "ahci_controller.h"
#include "system_mass_storage.h"
#include "uart.h"
#include "exception_handler.h"
#include "system_paging.h"
#include "system_memory_bootstrap_setup.h"

#define MODULE_TAG u"KERNEL"

extern const CHAR16 KEY_LAYOUY_MAP[NUMBER_OF_SYSTEM_KEY_CODES];

static SYSTEM_CONFIGURATION_TABLE SystemConfigurationTable;
static UINT64 NumberOfPCIeDevices;
static PCIe_HEADER *PCIeDevices[32];

static UINT64 RdtsPointer = 0;

static SYSTEM_MEMORY_BOOTSTRAP_INFORMATION MemoryBootStrapInformation = { 0 };

static VOID API UartLogConsumer(CONST CHAR16* Message, CONST UINT32 Color)
{
    (void) Color;
    UartWriteString(Message);
}

UINT64 KernelDirectMappingVirtualOffset = 0;

VIRTUAL_ADDRESS API PhysicalToVirtual(PHYSICAL_ADDRESS PhysicalAddress)
{
    return PhysicalAddress + KernelDirectMappingVirtualOffset;
}

PHYSICAL_ADDRESS API VirtualToPhysical(VIRTUAL_ADDRESS VirtualAddress)
{
    return VirtualAddress - KernelDirectMappingVirtualOffset;
}

KERNEL_BOOT_INFORMATION KernelBootInformation;

STATUS API HigherHafKernelEntry(VOID)
{
    SYSTEM_VIRTUAL_MEMORY_SPACE *KernelMemorySpace = NULL_PTR;
    LogInit();
    LogRegisterConsumer(UartLogConsumer);

    LOG_INFO(u"Hello from above\n");
    LOG_INFO(u"Current Address :%x", (UINT64)HigherHafKernelEntry);
    KernelDirectMappingVirtualOffset = MemoryBootStrapInformation.DirectMapBaseAddress;

    GDT_ENTRY Entries[5];

    /* Null GDT entry */
    Entries[0].Limit = 0;
    Entries[0].Base = 0;
    Entries[0].AccessByte = 0;
    Entries[0].Flags = 0;

    /* Kernel Mode Code Segment */
    Entries[1].Limit = 0xFFFFF;
    Entries[1].Base = 0;
    Entries[1].AccessByte = 0x9A;
    Entries[1].Flags = 0x0A;

    /* Kernel Mode Data Segment */
    Entries[2].Limit = 0xFFFFF;
    Entries[2].Base = 0;
    Entries[2].AccessByte = 0x92;
    Entries[2].Flags = 0x0C;

    /* User Mode Code Segment */
    Entries[3].Limit = 0xFFFFF;
    Entries[3].Base = 0;
    Entries[3].AccessByte = 0xFA;
    Entries[3].Flags = 0x0A;

    /* User Mode Data Segment */
    Entries[4].Limit = 0xFFFFF;
    Entries[4].Base = 0;
    Entries[4].AccessByte = 0xF2;
    Entries[4].Flags = 0x0C;

    ASM("cli");
    GlobalDescriptorTableInit(Entries, 5);
    PicInit();
    PicDisable();
    InterruptDescriptorTableInit();
    ExceptionHandlerInit();

    if (E_OK != SystemPhysicalMemoryInit(&MemoryBootStrapInformation))
    {
        while(1);
    }

    if (E_OK != SystemVirtualMemoryInit(&MemoryBootStrapInformation))
    {
        while(1);
    }

    if (E_OK != SystemSlabInit())
    {
        while(1);
    }

    SystemVirtualMemoryGetKernelSpace(&KernelMemorySpace);

    UINT8 *Buffer = (UINT8 *)&SystemConfigurationTable;

    for (UINT64 i = 0; i < sizeof(SystemConfigurationTable); ++i)
    {
        Buffer[i] = 0;
    }

    Acpi2FillSystemConfigurationTable(RdtsPointer, &SystemConfigurationTable);
    LOG_INFO(u"ECAM base address: %x", SystemConfigurationTable.MemoryMappedConfigurationBaseAddress);
    LOG_INFO(u"Mapping ECAM Space");
    SystemVirtualMemoryMapPages
    (
        KernelMemorySpace,
        KernelDirectMappingVirtualOffset + SystemConfigurationTable.MemoryMappedConfigurationBaseAddress,
        SystemConfigurationTable.MemoryMappedConfigurationBaseAddress,
        0x10000,
        SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE,
        MemoryCacheUncacheable
    );
    SystemVirtualMemoryMapPages
    (
        KernelMemorySpace,
        KernelDirectMappingVirtualOffset + SystemConfigurationTable.LocalApicBaseAddress,
        SystemConfigurationTable.LocalApicBaseAddress,
        0x1,
        SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE,
        MemoryCacheUncacheable
    );
    SystemVirtualMemoryMapPages
    (
        KernelMemorySpace,
        KernelDirectMappingVirtualOffset + SystemConfigurationTable.IoApicBaseAddress,
        SystemConfigurationTable.IoApicBaseAddress,
        0x1,
        SYSTEM_PAGING_MEMORY_FLAG_READ_WRITE,
        MemoryCacheUncacheable
    );
    LOG_INFO(u"PCIe ECAM Space Mapped to %x", KernelDirectMappingVirtualOffset + SystemConfigurationTable.MemoryMappedConfigurationBaseAddress)
    PcieControllerInit(KernelDirectMappingVirtualOffset + SystemConfigurationTable.MemoryMappedConfigurationBaseAddress);
    PcieControllerGetDeviceList(PCIeDevices, &NumberOfPCIeDevices);

    LOG_INFO(u"Found %d PCIe Devices", NumberOfPCIeDevices);
    for (UINT64 i = 0; i < NumberOfPCIeDevices; ++i)
    {
        LOG_INFO(u"Class: 0x%x, Subclass: 0x%x, Programming Interface: 0x%x",
                 PCIeDevices[i]->ClassCode, PCIeDevices[i]->SubclassCode, PCIeDevices[i]->ProgrammingInterface);
    }

    InterruptDescriptorTableSetISR(SYSTEM_CALL_INTERRUPT_VECTOR, (UINT64)SystemCallDispatcher, TYPE_ATTRIBUTES_SYSCALL);
    InterruptDescriptorTableSetISR(KEYBOARD_CONTROLLER_INTERRUPT_VECTOR, (UINT64)KeyboardControllerInterruptHandler, TYPE_ATTRIBUTES_INTERRUPT);

    LocalApicInitialize(KernelDirectMappingVirtualOffset + SystemConfigurationTable.LocalApicBaseAddress);
    IoApicInit(KernelDirectMappingVirtualOffset + SystemConfigurationTable.IoApicBaseAddress);
    IoApicRedirectInterrupt(KEYBOARD_CONTROLLER_INTERRUPT_SOURCE_VECTOR, KEYBOARD_CONTROLLER_INTERRUPT_VECTOR);
    PS2ControllerInit();
    KeyboardControllerInit();

    ASM("sti");

    for (UINT8 Index = 0; Index < 255 ; Index++)
    {
        UINT8 Unused;
        PortReadByte(0x64, &Unused);
        while (Unused & 1)
        {
            PortReadByte(0x60, &Unused);
            PortReadByte(0x64, &Unused);
        }
    }

    while (1)
    {
        SYSTEM_KEYBOARD_SCAN_CODE KeyCode = 0;
        CHAR16 KeyCharCode[2];
        KeyCharCode[1] = 0;
        KeyboardControllerGetNextKey(&KeyCode);
        KeyCharCode[0] = KEY_LAYOUY_MAP[KeyCode];

        if (0 != KeyCharCode[0])
        {
            LOG_INFO(u"Pressed: %s", KeyCharCode);
        }
    }

    LOG_INFO(u"%s", u"Pressed");

    while(1);
}

STATUS API KernelEntry(KERNEL_ARGUMENTS *KernelArguments)
{
    UartInit();
    LogInit();
    LogRegisterConsumer(UartLogConsumer);
    LOG_INFO(u"\nWelcome To Bonta Operating Systems\n");
    RdtsPointer = KernelArguments->RootSystemDescriptorPointer;
    MemoryBootStrapInformation.MemoryDescriptorRegions = (PHYSICAL_ADDRESS)KernelArguments->SystemMemory->MemoryDescriptors;
    MemoryBootStrapInformation.MemoryDescriptorRegionCount = KernelArguments->SystemMemory->NumberOfMemoryDescriptors;
    SystemMemoryBootstrapSetupHigherHalfKernel(&MemoryBootStrapInformation);
}
