#ifndef _SYSTEM_VIRTUAL_MEMORY_H_
#define _SYSTEM_VIRTUAL_MEMORY_H_

#include "platform_types.h"
#include "system_memory_types.h"
#include "system_memory_bootstrap_setup.h"

#define SYSTEM_VIRTUAL_MEMORY_FLAG_READ_WRITE        (1ULL << 0)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_EXEC              (1ULL << 2)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_GLOBAL_ENABLED    (1ULL << 3)
#define SYSTEM_VIRTUAL_MEMORY_FLAG_USERMODE          (1ULL << 4)

typedef struct _VIRTUAL_MEMORY_SPACE VIRTUAL_MEMORY_SPACE;

STATUS API SystemVirtualMemoryInit(IN CONST SYSTEM_MEMORY_BOOTSTRAP_INFORMATION *BootstrapInformation);

STATUS API SystemVirtualMemoryGetKernelSpace(OUT VIRTUAL_MEMORY_SPACE **KernelSpace);

STATUS API SystemVirtualMemoryCreateSpace(OUT VIRTUAL_MEMORY_SPACE **VirtualMemorySpace);

STATUS API SystemVirtualMemoryDestroySpace(IN OUT VIRTUAL_MEMORY_SPACE **VirtualMemorySpace);

STATUS API SystemVirtualMemorySwitchSpace(IN CONST VIRTUAL_MEMORY_SPACE *VirtualMemorySpace);

STATUS API SystemVirtualMemoryMapPages
(
    IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN PHYSICAL_ADDRESS PhysicalAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags,
    IN MEMORY_CACHE_TYPE MemoryCacheType
);

STATUS API SystemVirtualMemoryUnmapPages
(
    IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount
);

STATUS API SystemVirtualMemoryUpdateFlags
(
    IN VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    IN UINT64 PageCount,
    IN UINT64 Flags
);

STATUS API SystemVirtualMemoryQuery
(
    IN CONST VIRTUAL_MEMORY_SPACE *VirtualMemorySpace,
    IN VIRTUAL_ADDRESS VirtualAddress,
    OUT OPTIONAL PHYSICAL_ADDRESS *PhysicalAddress,
    OUT OPTIONAL UINT64 *Flags,
    OUT OPTIONAL MEMORY_CACHE_TYPE *MemoryCacheType
);

#endif /* _SYSTEM_VIRTUAL_MEMORY_H_ */