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
 * RTC72421.c
 *
 * Epson RTC-72421 real-time clock.
 */

#include <string.h>
#include <time.h>

#include <time/rtime.h>

#include "RTC72421.h"

static int rtc_days_in_month(int month, int year)
{
   static const UINT8 days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

   if (month == 1 && ((!(year % 4) && year % 100) || !(year % 400)))
      return 29;
   return days[month];
}

UINT8 rtc_read(const rtc_t *rtc, unsigned reg)
{
   switch (reg & 0xF)
   {
      case 0:
         return (rtc->second % 10) & 0xF;
      case 1:
         return (rtc->second / 10) & 0x7;
      case 2:
         return (rtc->minute % 10) & 0xF;
      case 3:
         return (rtc->minute / 10) & 0x7;
      case 4:
         return (rtc->hour % 10) & 0xF;
      case 5:
         return (rtc->hour / 10) & 0x7;
      case 6:
         return (rtc->day % 10) & 0xF;
      case 7:
         return (rtc->day / 10) & 0x3;
      case 8:
         return ((rtc->month + 1) % 10) & 0xF;
      case 9:
         return ((rtc->month + 1) / 10) & 0x1;
      case 10:
         return (rtc->year % 10) & 0xF;
      case 11:
         return ((rtc->year % 100) / 10) & 0xF;
      case 12:
         return rtc->weekday & 0x7;
      default:
         break;
   }
   return 0;
}

void rtc_set_frame_rate(rtc_t *rtc, float frames_per_second)
{
   rtc->frame_rate = frames_per_second > 1.0f
      ? (UINT32)((double)frames_per_second * 1000000.0 + 0.5) : 60000000;
}

void rtc_run_frame(rtc_t *rtc)
{
   rtc->fraction += 1000000;
   if (rtc->fraction < rtc->frame_rate)
      return;
   rtc->fraction -= rtc->frame_rate;

   if (++rtc->second < 60)
      return;
   rtc->second = 0;
   if (++rtc->minute < 60)
      return;
   rtc->minute = 0;
   if (++rtc->hour < 24)
      return;
   rtc->hour    = 0;
   rtc->weekday = (rtc->weekday + 1) % 7;
   if (++rtc->day <= rtc_days_in_month(rtc->month, 1900 + rtc->year))
      return;
   rtc->day = 1;
   if (++rtc->month < 12)
      return;
   rtc->month = 0;
   rtc->year++;
}

void rtc_init(rtc_t *rtc)
{
   const time_t now = time(NULL);
   struct tm host;

   memset(&host, 0, sizeof(host));
   host.tm_mday = 1;
   rtime_localtime(&now, &host);
   rtc->second   = host.tm_sec;
   rtc->minute   = host.tm_min;
   rtc->hour     = host.tm_hour;
   rtc->day      = host.tm_mday;
   rtc->month    = host.tm_mon;
   rtc->year     = host.tm_year;
   rtc->weekday  = host.tm_wday;
   rtc->fraction = 0;
   rtc_set_frame_rate(rtc, 60.0f);
}

void rtc_save_state(const rtc_t *rtc, blockfile_t *file)
{
   INT32 data[8];

   data[0] = rtc->second;
   data[1] = rtc->minute;
   data[2] = rtc->hour;
   data[3] = rtc->day;
   data[4] = rtc->month;
   data[5] = rtc->year;
   data[6] = rtc->weekday;
   data[7] = (INT32)rtc->fraction;
   blockfile_new_block(file, "RTC", "Src/Model3/RTC72421.cpp");
   blockfile_write(file, data, sizeof(data));
}

void rtc_load_state(rtc_t *rtc, blockfile_t *file)
{
   INT32 data[8];

   if (     !blockfile_find_block(file, "RTC")
         || !blockfile_read(file, data, sizeof(data))
         || (UINT32)data[0] > 59 || (UINT32)data[1] > 59 || (UINT32)data[2] > 23
         || (UINT32)data[3] > 31 || (UINT32)data[4] > 11 || (UINT32)data[5] > 9999
         || (UINT32)data[6] > 6)
      return;
   rtc->second   = data[0];
   rtc->minute   = data[1];
   rtc->hour     = data[2];
   rtc->day      = data[3];
   rtc->month    = data[4];
   rtc->year     = data[5];
   rtc->weekday  = data[6];
   rtc->fraction = (UINT32)data[7];
}
