/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Logger.h
 *
 * Message logging. The OSD code installs a sink that messages go to; without
 * one they are dropped.
 */

#ifndef INCLUDED_LOGGER_H
#define INCLUDED_LOGGER_H

#include <stdarg.h>

#include "Types.h"
#include "Version.h"

#ifdef __cplusplus
extern "C" {
#endif

enum log_level
{
   LOG_LEVEL_DEBUG = 0,
   LOG_LEVEL_INFO,
   LOG_LEVEL_ERROR
};

typedef void (*log_sink_t)(enum log_level level, const char *fmt, va_list args);

void SetLogSink(log_sink_t sink);

/* What the emulator is doing, for debug builds. Elsewhere neither the call nor
 * its arguments are compiled in. */
void DebugLogMessage(const char *fmt, ...);
#ifdef DEBUG
#define DebugLog DebugLogMessage
#else
#define DebugLog while (0) DebugLogMessage
#endif

/* Session information */
void InfoLog(const char *fmt, ...);

/* Errors. Always gives FAIL, to be returned. */
#ifdef __cplusplus
Result ErrorLog(const char *fmt, ...);
#else
enum Result ErrorLog(const char *fmt, ...);
#endif

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_LOGGER_H */
