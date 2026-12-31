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

#ifndef _SYSTEM_VOLUME_H_
#define _SYSTEM_VOLUME_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "storage/partition_scheme.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

/* One partition of one disk. Its sectors count from 0 */
typedef struct _SYSTEM_VOLUME SYSTEM_VOLUME;

typedef struct _SYSTEM_VOLUME_INFORMATION
{
    UINT64 SectorCount;
    UINT32 SectorByteCount;

    /* What the partition is meant for, for example an EFI system partition */
    PARTITION_GUID Type;

    /* Stays the same across reboots */
    PARTITION_GUID UniqueIdentifier;
} SYSTEM_VOLUME_INFORMATION;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemVolumeInit(VOID);

/* Makes a volume of every partition of every disk. The first failure is returned */
STATUS API SystemVolumeStart(VOID);

/* E_NOT_FOUND after the last one */
STATUS API SystemVolumeGetByIndex(OUT CONST SYSTEM_VOLUME **Volume, IN UINT64 Index);

STATUS API SystemVolumeGetInformation(OUT SYSTEM_VOLUME_INFORMATION *Information, IN CONST SYSTEM_VOLUME *Volume);

/* Sector counts from the start of the volume. Nothing outside the volume can be read */
STATUS API SystemVolumeRead(OUT VOID *Destination, IN CONST SYSTEM_VOLUME *Volume, IN UINT64 Sector, IN UINT32 SectorCount);

#endif /* _SYSTEM_VOLUME_H_ */
