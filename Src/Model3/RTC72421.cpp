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
 * RTC72421.cpp
 * 
 * Epson RTC-72421 implementation. 
 *
 * TO-DO List:
 * -----------
 * - Writes do nothing yet.
 */

#include "RTC72421.h"

#include <cstring>
#include <ctime>
#include <time/rtime.h>
#include "Supermodel.h"


/******************************************************************************
 Emulation Functions
******************************************************************************/

UINT8 CRTC72421::ReadRegister(unsigned reg)
{
	switch (reg&0xF)
	{
		case 0:		// 1-second digit
			return (m_time.tm_sec % 10) & 0xF;
		case 1:		// 10-seconds digit
			return (m_time.tm_sec / 10) & 0x7;
		case 2:		// 1-minute digit
			return (m_time.tm_min % 10) & 0xF;
		case 3:		// 10-minute digit
			return (m_time.tm_min / 10) & 0x7;
		case 4:		// 1-hour digit
			return (m_time.tm_hour % 10) & 0xF;
		case 5:		// 10-hours digit
			return (m_time.tm_hour / 10) & 0x7;
		case 6:		// 1-day digit (days in month)
			return (m_time.tm_mday % 10) & 0xF;
		case 7:		// 10-days digit
			return (m_time.tm_mday / 10) & 0x3;
		case 8:		// 1-month digit
			return ((m_time.tm_mon + 1) % 10) & 0xF;
		case 9:		// 10-months digit
			return ((m_time.tm_mon + 1) / 10) & 0x1;
		case 10:	// 1-year digit
			return (m_time.tm_year % 10) & 0xF;
		case 11:	// 10-years digit
			return ((m_time.tm_year % 100) / 10) & 0xF;
		case 12:	// day of the week
			return m_time.tm_wday & 0x7;
		case 13:
			break;
		case 14:
			break;
		case 15:
			break;
	}
	
	return 0;
}

void CRTC72421::WriteRegister(unsigned reg, UINT8 data)
{
	// TO-DO: emulate me!
}

void CRTC72421::SetFrameRate(float framesPerSecond)
{
	m_frameRate = (framesPerSecond > 1.0f) ? (UINT32)((double)framesPerSecond * 1000000.0 + 0.5) : 60000000;
}

static int DaysInMonth(int month, int year)
{
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
	return days[month] + ((month == 1 && leap) ? 1 : 0);
}

void CRTC72421::RunFrame(void)
{
	m_fraction += 1000000;
	if (m_fraction < m_frameRate)
		return;
	m_fraction -= m_frameRate;

	if (++m_time.tm_sec < 60)
		return;
	m_time.tm_sec = 0;
	if (++m_time.tm_min < 60)
		return;
	m_time.tm_min = 0;
	if (++m_time.tm_hour < 24)
		return;
	m_time.tm_hour = 0;
	m_time.tm_wday = (m_time.tm_wday + 1) % 7;
	if (++m_time.tm_mday <= DaysInMonth(m_time.tm_mon, 1900 + m_time.tm_year))
		return;
	m_time.tm_mday = 1;
	if (++m_time.tm_mon < 12)
		return;
	m_time.tm_mon = 0;
	m_time.tm_year++;
}

void CRTC72421::SaveState(CBlockFile *SaveState)
{
	INT32 data[8] = { m_time.tm_sec, m_time.tm_min, m_time.tm_hour, m_time.tm_mday,
		m_time.tm_mon, m_time.tm_year, m_time.tm_wday, (INT32)m_fraction };
	SaveState->NewBlock("RTC", __FILE__);
	SaveState->Write(data, sizeof(data));
}

void CRTC72421::LoadState(CBlockFile *SaveState)
{
	INT32 data[8];
	if (Result::OKAY != SaveState->FindBlock("RTC"))
		return;
	if (SaveState->Read(data, sizeof(data)) != sizeof(data) || data[4] < 0 || data[4] > 11)
		return;
	m_time.tm_sec = data[0];
	m_time.tm_min = data[1];
	m_time.tm_hour = data[2];
	m_time.tm_mday = data[3];
	m_time.tm_mon = data[4];
	m_time.tm_year = data[5];
	m_time.tm_wday = data[6];
	m_fraction = (UINT32)data[7];
}

void CRTC72421::Reset(void)
{
	// nothing to do
}


/******************************************************************************
 Initialization and Shutdown
******************************************************************************/

void CRTC72421::Init(void)
{
	// this function really only exists for consistency with other device classes
}

CRTC72421::CRTC72421(void)
{
	const time_t now = time(nullptr);
	memset(&m_time, 0, sizeof(m_time));
	m_time.tm_mday = 1;
	rtime_localtime(&now, &m_time);
	SetFrameRate(60.0f);
	m_fraction = 0;
	DebugLog("Built RTC-72421\n");
}

CRTC72421::~CRTC72421(void)
{	
	DebugLog("Destroyed RTC-72421\n");
}
