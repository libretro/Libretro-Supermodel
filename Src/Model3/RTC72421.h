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
 * RTC72421.h
 *
 * Epson RTC-72421 real-time clock. It is set to the host's local time once,
 * when the machine is created, and then runs on emulated time. Writes to it are
 * not emulated.
 */

#ifndef INCLUDED_RTC72421_H
#define INCLUDED_RTC72421_H

#include "BlockFile.h"
#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rtc
{
   INT32 second, minute, hour;
   INT32 day;                   /* 1 to 31 */
   INT32 month;                 /* 0 to 11 */
   INT32 year;                  /* since 1900 */
   INT32 weekday;               /* 0 is Sunday */
   UINT32 fraction;             /* millionths of a frame since the last full second */
   UINT32 frame_rate;           /* in millionths of a frame per second */
} rtc_t;

/* Reads the host's clock. Sixty frames make a second. */
void rtc_init(rtc_t *rtc);
void rtc_set_frame_rate(rtc_t *rtc, float frames_per_second);

/* Advances the clock by one frame */
void rtc_run_frame(rtc_t *rtc);

/* One of the 16 registers: a decimal digit in the lower nibble */
UINT8 rtc_read(const rtc_t *rtc, unsigned reg);

/* States without the time leave the clock alone */
void rtc_save_state(const rtc_t *rtc, blockfile_t *file);
void rtc_load_state(rtc_t *rtc, blockfile_t *file);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_RTC72421_H */
