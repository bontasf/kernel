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

#include "platform_types.h"
#include "utils.h"
#include "system_log.h"
#include "driver_types.h"
#include "status.h"
#include "driver_header.h"
#include "driver_services.h"
#include "mass_storage/block_device.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

COMPILE_ASSERT(sizeof(STATUS) == 8, STATUS_IS_64_BITS);
COMPILE_ASSERT(sizeof(DRIVER_CONTEXT) == 8, DRIVER_CONTEXT_IS_64_BITS);
COMPILE_ASSERT(sizeof(DRIVER_DMA_VIEW) == 24, DRIVER_DMA_VIEW_IS_24_BYTES);
COMPILE_ASSERT(sizeof(DRIVER_UUID) == 16, DRIVER_UUID_IS_16_BYTES);
COMPILE_ASSERT(sizeof(DRIVER_INTERFACE_TYPE) == 4, DRIVER_INTERFACE_TYPE_IS_4_BYTES);
COMPILE_ASSERT(sizeof(HANDOFF_CLASS) == 4, HANDOFF_CLASS_IS_4_BYTES);
COMPILE_ASSERT(sizeof(DRIVER_INTERRUPT_MODE) == 4, DRIVER_INTERRUPT_MODE_IS_4_BYTES);
COMPILE_ASSERT(sizeof(DRIVER_HEADER) == 128, DRIVER_HEADER_IS_128_BYTES);
COMPILE_ASSERT(__builtin_offsetof(DRIVER_HEADER, StructSize) == 0, DRIVER_HEADER_STRUCT_SIZE_IS_FIRST);
COMPILE_ASSERT(__builtin_offsetof(DRIVER_HEADER, BinaryInterfaceVersion) == 4, DRIVER_HEADER_VERSION_IS_SECOND);
COMPILE_ASSERT(sizeof(DRIVER_CONFIGURATION) == 176, DRIVER_CONFIGURATION_IS_176_BYTES);
COMPILE_ASSERT(sizeof(DRIVER_SERVICES_COMMON) == 64, DRIVER_SERVICES_COMMON_IS_64_BYTES);
COMPILE_ASSERT(sizeof(DEVICE_SERVICES) == 40, DEVICE_SERVICES_IS_40_BYTES);
COMPILE_ASSERT(sizeof(BLOCK_UNIT_INFORMATION) == 88, BLOCK_UNIT_INFORMATION_IS_88_BYTES);
COMPILE_ASSERT(sizeof(BLOCK_DEVICE_OPERATIONS) == 40, BLOCK_DEVICE_OPERATIONS_IS_40_BYTES);
COMPILE_ASSERT(sizeof(BLOCK_DEVICE) == 176, BLOCK_DEVICE_IS_176_BYTES);
COMPILE_ASSERT(__builtin_offsetof(BLOCK_DEVICE, Header) == 0, BLOCK_DEVICE_STARTS_WITH_ITS_HEADER);
COMPILE_ASSERT(STATUS_CLASS(E_OK) == CLASS_OK, E_OK_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_OUT_OF_MEMORY) == CLASS_NOT_STARTED, E_OUT_OF_MEMORY_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_BUSY) == CLASS_NOT_STARTED, E_BUSY_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_TIMED_OUT) == CLASS_NOT_STARTED, E_TIMED_OUT_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_NO_DEVICE) == CLASS_NOT_STARTED, E_NO_DEVICE_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_IO_ERROR) == CLASS_PARTIAL, E_IO_ERROR_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_ABORTED) == CLASS_PARTIAL, E_ABORTED_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_DRIVER_FAULT) == CLASS_PARTIAL, E_DRIVER_FAULT_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_INTERNAL_ERROR) == CLASS_PARTIAL, E_INTERNAL_ERROR_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_INVALID_PARAMETER) == CLASS_USAGE, E_INVALID_PARAMETER_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_NOT_FOUND) == CLASS_USAGE, E_NOT_FOUND_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_ACCESS_DENIED) == CLASS_USAGE, E_ACCESS_DENIED_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_NOT_SUPPORTED) == CLASS_STATE, E_NOT_SUPPORTED_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_OBJECT_STALE) == CLASS_STATE, E_OBJECT_STALE_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_SLOT_QUARANTINED) == CLASS_STATE, E_SLOT_QUARANTINED_CLASS);
COMPILE_ASSERT(STATUS_CLASS(E_CORRUPT) == CLASS_STATE, E_CORRUPT_CLASS);
