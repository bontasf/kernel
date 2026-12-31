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

#ifndef _SYSTEM_PARTITION_H_
#define _SYSTEM_PARTITION_H_

/***************************************************************************************************
 *  INCLUDES
 **************************************************************************************************/

#include "platform_types.h"
#include "storage/partition_scheme.h"
#include "system_block.h"

/***************************************************************************************************
 *  TYPES
 **************************************************************************************************/

/* The partition table of one disk, in memory from open to close */
typedef struct _SYSTEM_PARTITION_TABLE SYSTEM_PARTITION_TABLE;

/***************************************************************************************************
 *  PUBLIC FUNCTIONS
 **************************************************************************************************/

STATUS API SystemPartitionInit(VOID);

/* Starts the partition scheme drivers. The first failure is returned */
STATUS API SystemPartitionStart(VOID);

/* E_NOT_SUPPORTED when no scheme knows the disk, E_CORRUPT when one does but the table is damaged */
STATUS API SystemPartitionOpenTable(OUT SYSTEM_PARTITION_TABLE **Table, IN CONST RESOURCE_ID *Device);

/* E_NOT_FOUND after the last one. What comes out lies inside the disk */
STATUS API SystemPartitionGetPartition(IN CONST SYSTEM_PARTITION_TABLE *Table, OUT PARTITION *Partition, IN UINT64 Index);

STATUS API SystemPartitionCloseTable(IN OUT SYSTEM_PARTITION_TABLE **Table);

#endif /* _SYSTEM_PARTITION_H_ */
