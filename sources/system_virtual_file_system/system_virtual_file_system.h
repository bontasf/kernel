/*
 * Copyright (C) 2027 Sebastiano-Florin Bonta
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

#ifndef _SYSTEM_VIRTUAL_FILE_SYSTEM_H_
#define _SYSTEM_VIRTUAL_FILE_SYSTEM_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "storage/file_system.h"
#include "system_object.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

/* Makes the boot volume "/". E_NOT_FOUND when no volume holds the kernel */
STATUS API SystemVirtualFileSystemStart(VOID);

/* An absolute path, for example "/BONTAOS/KERNEL.BIN". SystemFileSystemRead and SystemFileSystemClose do the rest */
STATUS API SystemVirtualFileSystemOpen(OUT OBJECT_ID *Object, OUT FILE_SYSTEM_OBJECT_INFORMATION *Information, IN CONST FILE_SYSTEM_PATH *Path);

#endif /* _SYSTEM_VIRTUAL_FILE_SYSTEM_H_ */
