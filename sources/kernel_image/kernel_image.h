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

#ifndef _KERNEL_IMAGE_H_
#define _KERNEL_IMAGE_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"

/***************************************************************************************************
 *  PUBLIC VARIABLES
 **************************************************************************************************/

extern CONST UINT8 KernelImageStart[];
extern CONST UINT8 KernelImageEnd[];

extern CONST UINT8 KernelImageTextStart[];
extern CONST UINT8 KernelImageTextEnd[];

extern CONST UINT8 KernelImageReadOnlyDataStart[];
extern CONST UINT8 KernelImageReadOnlyDataEnd[];

extern CONST UINT8 KernelImageRelocatedReadOnlyDataStart[];
extern CONST UINT8 KernelImageRelocatedReadOnlyDataEnd[];

extern CONST UINT8 KernelImageDataStart[];
extern CONST UINT8 KernelImageDataEnd[];

#endif /* _KERNEL_IMAGE_H_ */
