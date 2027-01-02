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
#include "system_virtual_range.h"
#include "system_heap.h"
#include "system_kernel_stack.h"
#include "system_device_memory.h"
#include "system_dma_region.h"
#include "system_driver_instance.h"
#include "system_driver_slot.h"
#include "system_completion.h"
#include "system_block.h"
#include "system_time.h"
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
#include "system_pcie.h"
#include "system_device_context.h"
#include "system_storage_manager.h"
#include "system_partition.h"
#include "system_volume.h"
#include "system_object.h"
#include "system_file_system.h"
#include "system_virtual_file_system.h"
#include "uart.h"
#include "exception_handler.h"
#include "system_paging.h"
#include "system_memory_bootstrap_setup.h"

#define MODULE_TAG u"KERNEL"

/* The first sector of a FAT32 volume holds "FAT32   " here */
#define KERNEL_VOLUME_TEXT_OFFSET (82)
#define KERNEL_VOLUME_TEXT_LENGTH (8)

/* image_creator puts the kernel here. The length is without the NUL */
#define KERNEL_FILE_PATH u"/BONTAOS/KERNEL.BIN"
#define KERNEL_FILE_PATH_LENGTH ((sizeof(KERNEL_FILE_PATH) / sizeof(CHAR16)) - 1)
#define KERNEL_FILE_PIECE_BYTE_COUNT (65536)

#define KERNEL_CHECKSUM_POLYNOMIAL (0xEDB88320)
#define KERNEL_BITS_PER_BYTE (8)

extern const CHAR16 KEY_LAYOUY_MAP[NUMBER_OF_SYSTEM_KEY_CODES];

static SYSTEM_CONFIGURATION_TABLE SystemConfigurationTable;

static UINT64 RdtsPointer = 0;

static SYSTEM_MEMORY_BOOTSTRAP_INFORMATION MemoryBootStrapInformation = { 0 };

/* Physical address of the loader's handoff, kept for after the jump */
static PHYSICAL_ADDRESS KernelArgumentsPhysicalAddress = 0;

static VIDEO_ADAPTER KernelVideoAdapter = { 0 };

static HII_CHARACTERS *KernelFont = NULL_PTR;

static CONSOLE_CONTROLLER *KernelConsole = NULL_PTR;

static VOID API ConsoleLogConsumer(CONST CHAR16 *Message, CONST UINT32 Color)
{
    (VOID) Color;
    (VOID) KernelConsole->PrintText(KernelConsole, Message);
}

static STATUS API KernelDisplayInit(VOID)
{
    STATUS Status = E_OK;
    CONST KERNEL_ARGUMENTS *KernelArguments = NULL_PTR;
    CONST VIDEO_ADAPTER *LoaderVideoAdapter = NULL_PTR;
    CONST HII_CHARACTERS *LoaderFont = NULL_PTR;
    VIRTUAL_ADDRESS FrameBufferAddress = 0;

    if (0 == KernelArgumentsPhysicalAddress)
    {
        LOG_ERROR(u"DisplayInit: the loader's handoff address was not kept");
        Status = E_NOT_OK;
        goto Cleanup;
    }

    /* The handoff, the video adapter and the font lie in loader memory, which the direct map covers */
    KernelArguments = (CONST KERNEL_ARGUMENTS *)PhysicalToVirtual(KernelArgumentsPhysicalAddress);
    LoaderVideoAdapter = (CONST VIDEO_ADAPTER *)PhysicalToVirtual((PHYSICAL_ADDRESS)KernelArguments->VideoAdapter);
    LoaderFont = (CONST HII_CHARACTERS *)PhysicalToVirtual((PHYSICAL_ADDRESS)KernelArguments->CharatersBitmap);

    MemoryCopy(&KernelVideoAdapter, LoaderVideoAdapter, sizeof(KernelVideoAdapter));
    Status = SystemDeviceMemoryMap(&FrameBufferAddress, KernelVideoAdapter.FrameBufferBase, KernelVideoAdapter.FrameBufferSize, MemoryCacheWriteCombining);
    if (E_OK != Status)
    {
        LOG_ERROR(u"DisplayInit: mapping the framebuffer %x (%u bytes) failed with status %x", KernelVideoAdapter.FrameBufferBase, KernelVideoAdapter.FrameBufferSize, Status);
        goto Cleanup;
    }
    KernelVideoAdapter.FrameBufferBase = FrameBufferAddress;

    Status = SystemHeapAllocate((VOID **)&KernelFont, sizeof(*KernelFont));
    if (E_OK != Status)
    {
        LOG_ERROR(u"DisplayInit: no memory for the font, status %x", Status);
        goto Cleanup;
    }

    /* The glyph pointers are the loader's physical addresses; the kernel reads them through the direct map */
    for (UINT64 LetterIndex = 0; LetterIndex < (sizeof(KernelFont->Letters) / sizeof(KernelFont->Letters[0])); LetterIndex ++)
    {
        KernelFont->Letters[LetterIndex].LetterWidth = LoaderFont->Letters[LetterIndex].LetterWidth;
        KernelFont->Letters[LetterIndex].LetterHeight = LoaderFont->Letters[LetterIndex].LetterHeight;
        KernelFont->Letters[LetterIndex].LetterBuffer = (UINT8 *)PhysicalToVirtual((PHYSICAL_ADDRESS)LoaderFont->Letters[LetterIndex].LetterBuffer);
    }

    (VOID) SystemFontsInit(KernelFont);

    Status = SystemVideoInit(&KernelVideoAdapter);
    if (E_OK != Status)
    {
        LOG_ERROR(u"DisplayInit: video init failed with status %x", Status);
        goto Cleanup;
    }

    Status = ConsoleControllerInit(0, 0, KernelVideoAdapter.Info.HorizontalResolution, KernelVideoAdapter.Info.VerticalResolution, &KernelConsole);
    if (E_OK != Status)
    {
        LOG_ERROR(u"DisplayInit: console init failed with status %x", Status);
        goto Cleanup;
    }

    (VOID) KernelConsole->Flush(KernelConsole);
    LogRegisterConsumer(ConsoleLogConsumer);
    LOG_INFO(u"Screen console ready: %u x %u, framebuffer at %x", (UINT64)KernelVideoAdapter.Info.HorizontalResolution, (UINT64)KernelVideoAdapter.Info.VerticalResolution, FrameBufferAddress);

Cleanup:
    return Status;
}

static STATUS API KernelPcieInit(VOID)
{
    STATUS Status = E_OK;
    UINT64 Index = 0;
    UINT64 SegmentCount = 0;
    PHYSICAL_ADDRESS BaseAddress = 0;
    UINT16 SegmentGroup = 0;
    UINT8 FirstBus = 0;
    UINT8 LastBus = 0;

    while (E_OK == Status)
    {
        BaseAddress = 0;

        Status = Acpi2GetMcfgEntry(&BaseAddress, &SegmentGroup, &FirstBus, &LastBus, Index);
        if (E_OK == Status)
        {
            if (E_OK == SystemPcieSegmentAdd(BaseAddress, SegmentGroup, FirstBus, LastBus))
            {
                SegmentCount = SegmentCount + 1;
            }
            else
            {
                LOG_ERROR(u"PCIe goes on without segment %u, buses %u to %u", (UINT64)SegmentGroup, (UINT64)FirstBus, (UINT64)LastBus);
            }

            Index = Index + 1;
        }
    }

    if ((E_NOT_FOUND == Status) && (0 != SegmentCount))
    {
        Status = SystemPcieEnumerate();
    }

    return Status;
}

/* Shows that the whole path down to the disk works */
static STATUS API KernelPrintVolumeText(VOID)
{
    STATUS Status = E_OK;
    STATUS FreeStatus = E_OK;
    CONST SYSTEM_VOLUME *Volume = NULL_PTR;
    SYSTEM_VOLUME_INFORMATION Information;
    UINT8 *Sector = NULL_PTR;
    CHAR16 Text[KERNEL_VOLUME_TEXT_LENGTH + 1];

    Status = SystemVolumeGetByIndex(&Volume, 0);
    if (E_NOT_FOUND == Status)
    {
        LOG_INFO(u"No volume to read from");
        Status = E_OK;
        goto Cleanup;
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintVolumeText: finding volume 0 failed with status %x", Status);
        goto Cleanup;
    }

    MemorySet(&Information, 0, sizeof(Information));
    Status = SystemVolumeGetInformation(&Information, Volume);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintVolumeText: no information for volume 0, status %x", Status);
        goto Cleanup;
    }

    Status = SystemHeapAllocate((VOID **)&Sector, Information.SectorByteCount);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintVolumeText: no memory for a sector of %u bytes, status %x", (UINT64)Information.SectorByteCount, Status);
        goto Cleanup;
    }

    Status = SystemVolumeRead(Sector, Volume, 0, 1);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintVolumeText: reading sector 0 failed with status %x", Status);
        goto Cleanup;
    }

    Char8ToChar16((CONST CHAR8 *)&Sector[KERNEL_VOLUME_TEXT_OFFSET], Text, KERNEL_VOLUME_TEXT_LENGTH);
    LOG_INFO(u"Volume 0, sector 0, byte %u: \"%s\"", (UINT64)KERNEL_VOLUME_TEXT_OFFSET, Text);

Cleanup:
    if (NULL_PTR != Sector)
    {
        FreeStatus = SystemHeapFree((VOID **)&Sector);
        if (E_OK != FreeStatus)
        {
            LOG_ERROR(u"PrintVolumeText: freeing the sector failed with status %x", FreeStatus);
            if (E_OK == Status)
            {
                Status = FreeStatus;
            }
        }
    }

    return Status;
}

/* CRC-32 as in zlib; start with 0 */
static STATUS API KernelChecksumAdd(IN OUT UINT32 *Checksum, IN CONST UINT8 *Bytes, IN UINT64 ByteCount)
{
    STATUS Status = E_OK;
    UINT32 Value = 0;

    if ((NULL_PTR == Checksum) || (NULL_PTR == Bytes))
    {
        LOG_ERROR(u"ChecksumAdd: checksum %x or bytes %x is NULL", (UINT64)Checksum, (UINT64)Bytes);
        Status = E_INVALID_PARAMETER;
        goto Cleanup;
    }

    Value = ~(*Checksum);
    for (UINT64 ByteIndex = 0; ByteIndex < ByteCount; ByteIndex ++)
    {
        Value = Value ^ Bytes[ByteIndex];
        for (UINT64 BitIndex = 0; BitIndex < KERNEL_BITS_PER_BYTE; BitIndex ++)
        {
            if (0 != (Value & 1))
            {
                Value = (Value >> 1) ^ KERNEL_CHECKSUM_POLYNOMIAL;
            }
            else
            {
                Value = Value >> 1;
            }
        }
    }

    *Checksum = ~Value;

Cleanup:
    return Status;
}

/* Reads a whole file by its path and shows its checksum */
static STATUS API KernelPrintFile(VOID)
{
    STATUS Status = E_OK;
    STATUS CleanupStatus = E_OK;
    FILE_SYSTEM_PATH Path = {KERNEL_FILE_PATH, KERNEL_FILE_PATH_LENGTH};
    FILE_SYSTEM_OBJECT_INFORMATION Information;
    OBJECT_ID Object;
    UINT8 *Buffer = NULL_PTR;
    UINT64 Offset = 0;
    UINT64 ByteCountDone = 0;
    UINT32 Checksum = 0;
    BOOLEAN IsOpen = FALSE;
    BOOLEAN IsEnd = FALSE;

    Status = SystemVirtualFileSystemOpen(&Object, &Information, &Path);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintFile: opening %s failed with status %x", KERNEL_FILE_PATH, Status);
        goto Cleanup;
    }

    IsOpen = TRUE;
    Status = SystemHeapAllocate((VOID **)&Buffer, KERNEL_FILE_PIECE_BYTE_COUNT);
    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintFile: no memory for %u bytes, status %x", (UINT64)KERNEL_FILE_PIECE_BYTE_COUNT, Status);
        goto Cleanup;
    }

    while ((E_OK == Status) && (FALSE == IsEnd))
    {
        Status = SystemFileSystemRead(Buffer, &ByteCountDone, &Object, Offset, KERNEL_FILE_PIECE_BYTE_COUNT);
        if (E_OK == Status)
        {
            Status = KernelChecksumAdd(&Checksum, Buffer, ByteCountDone);
            Offset = Offset + ByteCountDone;
            IsEnd = (0 == ByteCountDone);
        }
    }

    if (E_OK != Status)
    {
        LOG_ERROR(u"PrintFile: reading %s at %u failed with status %x", KERNEL_FILE_PATH, Offset, Status);
        goto Cleanup;
    }

    LOG_INFO(u"%s: %u bytes, read %u, checksum %x", KERNEL_FILE_PATH, Information.ByteCount, Offset, (UINT64)Checksum);

Cleanup:
    if (NULL_PTR != Buffer)
    {
        CleanupStatus = SystemHeapFree((VOID **)&Buffer);
        if (E_OK != CleanupStatus)
        {
            LOG_ERROR(u"PrintFile: freeing the buffer failed with status %x", CleanupStatus);
            if (E_OK == Status)
            {
                Status = CleanupStatus;
            }
        }
    }

    if (TRUE == IsOpen)
    {
        CleanupStatus = SystemFileSystemClose(&Object);
        if (E_OK != CleanupStatus)
        {
            LOG_ERROR(u"PrintFile: closing %s failed with status %x", KERNEL_FILE_PATH, CleanupStatus);
            if (E_OK == Status)
            {
                Status = CleanupStatus;
            }
        }
    }

    return Status;
}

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

    if (E_OK != SystemVirtualRangeInit())
    {
        while(1);
    }

    if (E_OK != SystemHeapInit())
    {
        while(1);
    }

    if (E_OK != SystemKernelStackInit())
    {
        while(1);
    }

    if (E_OK != SystemDeviceMemoryInit())
    {
        while(1);
    }

    if (E_OK != SystemDmaRegionInit())
    {
        while(1);
    }

    if (E_OK != SystemDriverInstanceInit())
    {
        while(1);
    }

    if (E_OK != SystemDriverSlotInit())
    {
        while(1);
    }

    if (E_OK != SystemCompletionInit())
    {
        while(1);
    }

    if (E_OK != SystemBlockInit())
    {
        while(1);
    }

    if (E_OK != SystemPcieInit())
    {
        while(1);
    }

    if (E_OK != SystemDeviceContextInit())
    {
        while(1);
    }

    if (E_OK != SystemStorageManagerInit())
    {
        while(1);
    }

    if (E_OK != SystemPartitionInit())
    {
        while(1);
    }

    if (E_OK != SystemVolumeInit())
    {
        while(1);
    }

    if (E_OK != SystemObjectInit())
    {
        while(1);
    }

    if (E_OK != SystemFileSystemInit())
    {
        while(1);
    }

    SystemVirtualMemoryGetKernelSpace(&KernelMemorySpace);

    if (E_OK != KernelDisplayInit())
    {
        LOG_ERROR(u"No screen console, logging goes to the serial port only");
    }
    LOG_INFO(u"");
    LOG_INFO(u"Welcome to BontaOS");
    LOG_INFO(u"Memory: frames, address spaces, slabs, virtual ranges and the heap are up");

    VIRTUAL_ADDRESS LocalApicAddress = 0;
    VIRTUAL_ADDRESS IoApicAddress = 0;
    UINT8 *Buffer = (UINT8 *)&SystemConfigurationTable;

    for (UINT64 i = 0; i < sizeof(SystemConfigurationTable); ++i)
    {
        Buffer[i] = 0;
    }

    Acpi2FillSystemConfigurationTable(RdtsPointer, &SystemConfigurationTable);
    if (E_OK != SystemTimeInit(SystemConfigurationTable.HpetBaseAddress))
    {
        LOG_ERROR(u"No clock, a device that does not answer cannot be given up");
    }

    if (E_OK != KernelPcieInit())
    {
        LOG_ERROR(u"PCIe enumeration failed, devices are missing");
    }

    if (E_OK != SystemStorageManagerStart())
    {
        LOG_ERROR(u"Not every disk controller started, disks are missing");
    }

    if (E_OK != SystemPartitionStart())
    {
        LOG_ERROR(u"Not every partition scheme started, volumes are missing");
    }

    if (E_OK != SystemVolumeStart())
    {
        LOG_ERROR(u"Not every disk could be read, volumes are missing");
    }

    if (E_OK != SystemFileSystemStart())
    {
        LOG_ERROR(u"Not every file system started, files are missing");
    }

    if (E_OK != SystemVirtualFileSystemStart())
    {
        LOG_ERROR(u"No root, files cannot be opened by their path");
    }

    if (E_OK != KernelPrintVolumeText())
    {
        LOG_ERROR(u"Reading from the first volume failed");
    }

    if (E_OK != KernelPrintFile())
    {
        LOG_ERROR(u"Reading a file failed");
    }

    if (E_OK != SystemDeviceMemoryMap(&LocalApicAddress, SystemConfigurationTable.LocalApicBaseAddress, SYSTEM_MEMORY_PAGE_SIZE, MemoryCacheUncacheable))
    {
        LOG_ERROR(u"Mapping the local APIC failed");
        while(1);
    }

    if (E_OK != SystemDeviceMemoryMap(&IoApicAddress, SystemConfigurationTable.IoApicBaseAddress, SYSTEM_MEMORY_PAGE_SIZE, MemoryCacheUncacheable))
    {
        LOG_ERROR(u"Mapping the IO APIC failed");
        while(1);
    }

    InterruptDescriptorTableSetISR(SYSTEM_CALL_INTERRUPT_VECTOR, (UINT64)SystemCallDispatcher, TYPE_ATTRIBUTES_SYSCALL);
    InterruptDescriptorTableSetISR(KEYBOARD_CONTROLLER_INTERRUPT_VECTOR, (UINT64)KeyboardControllerInterruptHandler, TYPE_ATTRIBUTES_INTERRUPT);

    LocalApicInitialize(LocalApicAddress);
    IoApicInit(IoApicAddress);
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
    KernelArgumentsPhysicalAddress = (PHYSICAL_ADDRESS)KernelArguments;
    MemoryBootStrapInformation.MemoryDescriptorRegions = (PHYSICAL_ADDRESS)KernelArguments->SystemMemory->MemoryDescriptors;
    MemoryBootStrapInformation.MemoryDescriptorRegionCount = KernelArguments->SystemMemory->NumberOfMemoryDescriptors;
    SystemMemoryBootstrapSetupHigherHalfKernel(&MemoryBootStrapInformation);
}
