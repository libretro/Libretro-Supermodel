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
 * Logger.c
 *
 * Hands messages to the sink the OSD code installed.
 */

#include <stddef.h>

#include "OSD/Logger.h"

static log_sink_t s_sink = NULL;

void SetLogSink(log_sink_t sink)
{
   s_sink = sink;
}

void DebugLogMessage(const char *fmt, ...)
{
   va_list args;

   if (!s_sink)
      return;
   va_start(args, fmt);
   s_sink(LOG_LEVEL_DEBUG, fmt, args);
   va_end(args);
}

void InfoLog(const char *fmt, ...)
{
   va_list args;

   if (!s_sink)
      return;
   va_start(args, fmt);
   s_sink(LOG_LEVEL_INFO, fmt, args);
   va_end(args);
}

enum Result ErrorLog(const char *fmt, ...)
{
   va_list args;

   if (s_sink)
   {
      va_start(args, fmt);
      s_sink(LOG_LEVEL_ERROR, fmt, args);
      va_end(args);
   }
   return FAIL;
}
