# Copyright (C) 2024, 2026 Sebastiano-Florin Bonta
#
# This file is part of BontaOS.
#
# BontaOS is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# BontaOS is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with BontaOS.  If not, see <https://www.gnu.org/licenses/>.

.POSIX:
.PHONY: build clean always

COMPILER ?= llvm

include toolchain/$(COMPILER).mk

INCLUDE_DIRS = -Isources/kernel_arguments \
			   -Isources/system_memory/system_memory_bootstrap/system_memory_bootstrap_allocator \
			   -Isources/system_memory/system_memory_bootstrap/system_memory_bootstrap_relocator \
          	   -Isources/system_memory/system_memory_bootstrap \
			   -Isources/system_memory/system_paging \
			   -Isources/system_memory/system_physical_memory \
			   -Isources/system_memory/system_virtual_memory \
			   -Isources/system_memory/system_slab \
			   -Isources/system_memory/system_heap \
			   -Isources/system_memory/system_virtual_range \
			   -Isources/system_memory/system_kernel_stack \
			   -Isources/system_memory/system_device_memory \
			   -Isources/system_memory/system_dma_region \
			   -Isources/system_video \
			   -Isources/application_view \
			   -Isources/system_fonts \
			   -Isources/console_controller \
			   -Isources/system_log \
			   -Isources/system_time \
			   -Isources/global_descriptor_table \
			   -Isources/interrupt_descriptor_table \
			   -Isources/exception_handler \
			   -Isources/port \
			   -Isources/io_apic \
			   -Isources/acpi2_parser \
			   -Isources/pic \
			   -Isources/uart \
			   -Isources/local_apic \
			   -Isources/system_calls \
			   -Isources/keyboard_controller \
			   -Isources/keyboard_scan_code \
			   -Isources/ps2_controller \
			   -Isources/msr \
			   -Isources/system_driver/system_driver_registry \
			   -Isources/system_driver/system_driver_instance \
			   -Isources/system_driver/system_driver_services \
			   -Isources/system_driver/system_driver_slot \
			   -Isources/system_driver/system_completion \
			   -Isources/system_block \
			   -Isources/system_pcie \
			   -Isources/system_device_context \
			   -Isources/system_storage_manager \
			   -Isources/system_partition \
			   -Isources/system_volume \
			   -Isources/system_object \
			   -Isources/system_file_system \
			   -Isources/system_virtual_file_system \
               -I../bootloader/sources \
			   -I../platform \
			   -I../driver_interface \
			   -I../utils

SOURCES = sources/kernel.c \
          sources/system_memory/system_memory_bootstrap/system_memory_bootstrap_allocator/system_memory_bootstrap_allocator.c \
          sources/system_memory/system_memory_bootstrap/system_memory_bootstrap_relocator/system_memory_bootstrap_relocator.c \
          sources/system_memory/system_memory_bootstrap/system_memory_bootstrap_setup.c \
		  sources/system_memory/system_paging/system_paging.c \
          sources/system_memory/system_physical_memory/system_physical_memory.c \
          sources/system_memory/system_virtual_memory/system_virtual_memory.c \
          sources/system_memory/system_slab/system_slab.c \
          sources/system_memory/system_heap/system_heap.c \
          sources/system_memory/system_virtual_range/system_virtual_range.c \
          sources/system_memory/system_kernel_stack/system_kernel_stack.c \
          sources/system_memory/system_device_memory/system_device_memory.c \
          sources/system_memory/system_dma_region/system_dma_region.c \
          sources/system_video/system_video.c \
		  sources/application_view/application_view.c \
		  sources/system_fonts/system_fonts.c \
		  sources/console_controller/console_controller.c \
		  sources/system_log/system_log.c \
		  sources/system_time/system_time.c \
		  sources/global_descriptor_table/global_descriptor_table.c \
		  sources/interrupt_descriptor_table/interrupt_descriptor_table.c \
		  sources/exception_handler/exception_handler.c \
		  sources/system_calls/system_calls.c \
		  sources/keyboard_controller/keyboard_controller.c \
		  sources/keyboard_scan_code/keyboard_scan_code_set_1.c \
		  sources/keyboard_scan_code/keyboard_layout.c \
		  sources/ps2_controller/ps2_controller.c \
		  sources/system_driver/system_driver_interface_check/system_driver_interface_check.c \
		  sources/system_driver/system_driver_registry/system_driver_registry.c \
		  sources/system_driver/system_driver_instance/system_driver_instance.c \
		  sources/system_driver/system_driver_services/system_driver_services.c \
		  sources/system_driver/system_driver_slot/system_driver_slot.c \
		  sources/system_driver/system_completion/system_completion.c \
		  sources/system_block/system_block.c \
		  sources/system_pcie/system_pcie.c \
		  sources/system_device_context/system_device_context.c \
		  sources/system_storage_manager/system_storage_manager.c \
		  sources/system_partition/system_partition.c \
		  sources/system_volume/system_volume.c \
		  sources/system_object/system_object.c \
		  sources/system_file_system/system_file_system.c \
		  sources/system_virtual_file_system/system_virtual_file_system.c \
		  sources/local_apic/local_apic.c \
		  sources/io_apic/io_apic.c \
		  sources/uart/uart.c \
		  sources/acpi2_parser/acpi2_parser.c \
		  sources/acpi2_parser/xsdt_parser/xsdt_parser.c \
		  sources/acpi2_parser/sdth_parser/sdth_parser.c \
		  sources/acpi2_parser/madt_parser/madt_parser.c \
		  sources/acpi2_parser/mcfg_parser/mcfg_parser.c \
		  sources/acpi2_parser/hpet_parser/hpet_parser.c \
		  sources/pic/pic.c \
		  sources/port/port.c \
		  sources/msr/msr.c \
		  ../utils/utils.c

OUTPUT_DIRECTORY = out/$(COMPILER)

OBJECTS = $(patsubst %.c,$(OUTPUT_DIRECTORY)/%.o,$(subst ../,shared/,$(SOURCES)))
DEPENDENCIES = $(OBJECTS:.o=.d)

DRIVER_OBJECTS = ../drivers/ahci_driver/out/$(COMPILER)/ahci_driver.o \
				 ../drivers/guid_partition_table_driver/out/$(COMPILER)/guid_partition_table_driver.o \
				 ../drivers/fat32_driver/out/$(COMPILER)/fat32_driver.o

BUILD_TARGET = Kernel.bin
LINK_TARGET = $(OUTPUT_DIRECTORY)/$(BUILD_TARGET)

build: $(LINK_TARGET)
	mkdir -p build
	cp $(LINK_TARGET) build/$(BUILD_TARGET)

$(LINK_TARGET): $(OBJECTS) $(DRIVER_OBJECTS) toolchain/kernel.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJECTS) $(DRIVER_OBJECTS)

# The driver's own Makefile knows whether something changed
$(DRIVER_OBJECTS): always
	$(MAKE) -C ../drivers/$(basename $(@F)) build COMPILER=$(COMPILER)

$(OBJECTS): toolchain/$(COMPILER).mk

$(OUTPUT_DIRECTORY)/shared/%.o: ../%.c
	mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE_DIRS) -c $< -o $@

$(OUTPUT_DIRECTORY)/%.o: %.c
	mkdir -p $(@D)
	$(CC) $(CFLAGS) $(INCLUDE_DIRS) -c $< -o $@

$(OUTPUT_DIRECTORY)/sources/system_driver/system_driver_interface_check/system_driver_interface_check.o: CFLAGS += -Werror

-include $(DEPENDENCIES)

clean:
	rm -rf build out
