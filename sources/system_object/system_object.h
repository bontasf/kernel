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

#ifndef _SYSTEM_OBJECT_H_
#define _SYSTEM_OBJECT_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_types.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

/* Names one open object, for example a file. A number is never given out twice */
typedef struct _OBJECT_ID
{
    UINT64 Value;
} OBJECT_ID;

/* Who serves the object */
typedef struct _SYSTEM_OBJECT_OWNER
{
    UINT16 SlotIndex;

    /* The instance that opened it. No other instance knows the cookie */
    DRIVER_CONTEXT Context;
    DRIVER_COOKIE Cookie;
} SYSTEM_OBJECT_OWNER;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemObjectInit(VOID);

/* Before the driver's Open. The record says what is opened and is copied */
STATUS API SystemObjectCreate(OUT OBJECT_ID *Object, IN UINT16 SlotIndex, IN CONST VOID *Record, IN UINT64 RecordByteCount);

/* After the driver's Open. From here on the object can be used */
STATUS API SystemObjectSetOwner(IN CONST OBJECT_ID *Object, IN CONST DRIVER_CONTEXT *Context, IN CONST DRIVER_COOKIE *Cookie);

/* Around every call on the object. E_OBJECT_STALE when it is closed */
STATUS API SystemObjectAcquire(OUT SYSTEM_OBJECT_OWNER *Owner, IN CONST OBJECT_ID *Object);

STATUS API SystemObjectRelease(IN CONST OBJECT_ID *Object);

/* Before the driver's Close. E_BUSY while a call uses the object, and no new call gets in afterwards */
STATUS API SystemObjectBeginClose(OUT SYSTEM_OBJECT_OWNER *Owner, IN CONST OBJECT_ID *Object);

/* After the driver's Close, or when its Open failed */
STATUS API SystemObjectDestroy(IN CONST OBJECT_ID *Object);

#endif /* _SYSTEM_OBJECT_H_ */
