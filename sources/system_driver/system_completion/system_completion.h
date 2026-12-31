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

#ifndef _SYSTEM_COMPLETION_H_
#define _SYSTEM_COMPLETION_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "driver_types.h"
#include "system_driver_instance.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

typedef struct _SYSTEM_COMPLETION SYSTEM_COMPLETION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemCompletionInit(VOID);

STATUS API SystemCompletionCreate(OUT SYSTEM_COMPLETION **Completion, OUT UINT64 *Tag, IN CONST SYSTEM_DRIVER_INSTANCE *Owner);

STATUS API SystemCompletionPost(IN CONST DRIVER_CONTEXT *Poster, IN UINT64 Tag, IN STATUS Result);

STATUS API SystemCompletionWait(IN SYSTEM_COMPLETION *Completion, OUT STATUS *Result, IN UINT64 DeadlineNanoseconds);

STATUS API SystemCompletionRetire(IN OUT SYSTEM_COMPLETION **Completion);

#endif /* _SYSTEM_COMPLETION_H_ */
