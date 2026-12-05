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

#ifndef _KEYBOARD_SCAN_CODE_H_
#define _KEYBOARD_SCAN_CODE_H_

#include "platform_types.h"
#include "system_keyboard_scan_codes.h"

#define KEYBOARD_SCAN_CODE_SET 1

#if ((KEYBOARD_SCAN_CODE_SET != 1))
#error "Scan Code Set is not supported"
#endif

STATUS API KeyboardScanCodeIsBufferReady(IN CONST UINT8 *ScanCodes, IN CONST UINT64 NumberOfScanCodes, OUT BOOLEAN* Ready);
STATUS API KeyboardScanCodeGetSystemScanCode(IN CONST UINT8* ScanCodes, IN CONST UINT64 NumberOfScanCodes, OUT SYSTEM_KEYBOARD_SCAN_CODE* SystemScanCode);

#endif /* _KEYBOARD_SCAN_CODE_H_ */
