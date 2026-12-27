/*
 * Copyright (C) 2024, 2026 Sebastiano-Florin Bonta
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

#ifndef _SYSTEM_LOG_H_
#define _SYSTEM_LOG_H_

#include "platform_types.h"

#define LOG_LEVEL_DEBUG 0
#define LOG_LEVEL_INFO 1
#define LOG_LEVEL_WARNING 2
#define LOG_LEVEL_ERROR 3

#define LOG_LEVEL LOG_LEVEL_DEBUG
#define CONSOLE_LOGGING

typedef VOID (API *LOG_CONSUMER)(IN CONST CHAR16 *Message, IN CONST UINT32 MessageColor);

VOID LogInit(VOID);
VOID LogRegisterConsumer(CONST LOG_CONSUMER LogConsumer);
VOID LogDebug(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...);
VOID LogInfo(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...);
VOID LogWarning(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...);
VOID LogError(IN CONST CHAR16 *ModuleTag, IN CONST CHAR16 *Format, ...);
STATUS API LogWriteDriverLine(IN UINT32 Level, IN CONST CHAR16 *DriverName, IN CONST CHAR16 *Format, IN __builtin_ms_va_list Values);

#if LOG_LEVEL <= LOG_LEVEL_DEBUG
#define LOG_DEBUG(...) LogDebug(MODULE_TAG, __VA_ARGS__);
#else
#define LOG_DEBUG(...)
#endif

#if LOG_LEVEL <= LOG_LEVEL_INFO
#define LOG_INFO(...) LogInfo(MODULE_TAG, __VA_ARGS__);
#else
#define LOG_INFO(...)
#endif

#if LOG_LEVEL <= LOG_LEVEL_WARNING
#define LOG_WARNING(...) LogWarning(MODULE_TAG, __VA_ARGS__);
#else
#define LOG_WARNING(...)
#endif

#if LOG_LEVEL <= LOG_LEVEL_ERROR
#define LOG_ERROR(...) LogError(MODULE_TAG, __VA_ARGS__);
#else
#define LOG_ERROR(...)
#endif

#endif /* _SYSTEM_LOG_H_ */
