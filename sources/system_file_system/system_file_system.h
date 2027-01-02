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

#ifndef _SYSTEM_FILE_SYSTEM_H_
#define _SYSTEM_FILE_SYSTEM_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "storage/file_system.h"
#include "system_volume.h"
#include "system_object.h"

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemFileSystemInit(VOID);

/* Finds and starts the driver of every volume. The first failure is returned */
STATUS API SystemFileSystemStart(VOID);

/* E_NOT_SUPPORTED when no driver knows the volume, E_CORRUPT when one does but the volume is damaged */
STATUS API SystemFileSystemProbe(OUT CONST FILE_SYSTEM **Driver, IN CONST SYSTEM_VOLUME *Volume);

/* The slot that serves a volume. E_NOT_FOUND when the volume has no file system */
STATUS API SystemFileSystemFindSlot(OUT UINT16 *SlotIndex, IN CONST SYSTEM_VOLUME *Volume);

/* Every success needs one SystemFileSystemClose. E_NOT_FOUND: no such file */
STATUS API SystemFileSystemOpen(OUT OBJECT_ID *Object, OUT FILE_SYSTEM_OBJECT_INFORMATION *Information, IN UINT16 SlotIndex, IN CONST FILE_SYSTEM_PATH *Path);

/* Fewer bytes than asked only at the end of the file, 0 behind it. E_OBJECT_STALE: the file is closed or its driver was replaced */
STATUS API SystemFileSystemRead(OUT VOID *Destination, OUT UINT64 *ByteCountDone, IN CONST OBJECT_ID *Object, IN UINT64 Offset, IN UINT64 ByteCount);

/* Once closing has begun the object is gone, even when the driver reports a failure */
STATUS API SystemFileSystemClose(IN CONST OBJECT_ID *Object);

#endif /* _SYSTEM_FILE_SYSTEM_H_ */
