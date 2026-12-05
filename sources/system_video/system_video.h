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

#ifndef _SYSTEM_VIDEO_H_
#define _SYSTEM_VIDEO_H_

#include "platform_types.h"
#include "video_adapter_types.h"
#include "application_view.h"

STATUS API SystemVideoInit(IN CONST VIDEO_ADAPTER* VideoAdapter);

STATUS API SystemVideoRegisterApplicationView(IN CONST APPLICATION_VIEW* ApplicationView);

STATUS API SystemVideoRedraw(VOID);

#endif /* _SYSTEM_VIDEO_H_ */
