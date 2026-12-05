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

#ifndef _SYSTEM_MASS_STORAGE_H_
#define _SYSTEM_MASS_STORAGE_H_

#include "platform_types.h"
#include "pcie_controller.h"

STATUS API SystemMassStorageInit(VOID);

STATUS API SystemMassStorageRegisterAhciController(PCIe_HEADER *PCIeHeader);

STATUS API SystemMassStorageReadSectors(IN CONST CHAR16 *DevicePath, IN CONST UINT64 SectorOffset, IN CONST UINT64 NumberOfSectors, OUT VOID *Buffer);

STATUS API SystemMassStorageWriteSectors(IN CONST CHAR16 *DevicePath, IN CONST UINT64 SectorOffset, IN CONST UINT64 NumberOfSectors, IN CONST VOID *Buffer);

#endif /* _STSTEM_MASS_STORAGE_H_ */
