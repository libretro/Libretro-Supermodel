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
 * Header file defining the CRTC72421 class: RTC-72421 real-time clock.
 */

#ifndef INCLUDED_RTC72421_H
#define INCLUDED_RTC72421_H

#include <ctime>
#include "Types.h"
#include "BlockFile.h"

/*
 * CRTC72421:
 *
 * Epson RTC-72421 real-time clock. It is set to the host's local time once,
 * when the machine is created, and then runs on emulated time.
 */
class CRTC72421
{
public:
	/*
	 * ReadRegister(unsigned reg):
	 *
	 * Reads data from one of the RTC registers.
	 *
	 * Parameters:
	 *		reg		Register number (0-15).
	 *
	 * Returns:
	 *		Data in the lower nibble.
	 */
	UINT8 ReadRegister(unsigned reg);
	
	/*
	 * WriteRegister(unsigned reg, UINT8 data):
	 *
	 * Writes data to one of the RTC registers.
	 *
	 * Parameters:
	 *		reg		Register number (0-15).
	 *		data	Data to write.
	 */
	void WriteRegister(unsigned reg, UINT8 data);
	 
	/*
	 * SetFrameRate(framesPerSecond):
	 *
	 * Sets how many frames make up a second.
	 */
	void SetFrameRate(float framesPerSecond);

	/*
	 * RunFrame(void):
	 *
	 * Advances the clock by one frame.
	 */
	void RunFrame(void);

	/*
	 * SaveState(SaveState):
	 * LoadState(SaveState):
	 *
	 * Save and restore the time. States without it leave the clock alone.
	 */
	void SaveState(CBlockFile *SaveState);
	void LoadState(CBlockFile *SaveState);

	/*
	 * Reset(void):
	 *
	 * Does nothing. Provided for compability with other device objects. The
	 * RTC is battery-backed and always available.
	 */
	void Reset(void);
	
	/*
	 * Init(void):
	 *
	 * One-time initialization of the context. Must be called prior to all
	 * other members.
	 */
	void Init(void);
	 
	/*
	 * CRTC72421(void):
	 * ~CRTC72421(void):
	 *
	 * Constructor and destructor.
	 */
	CRTC72421(void);
	~CRTC72421(void);

private:
	struct tm m_time;
	UINT32 m_frameRate;	// in millionths of a frame per second
	UINT32 m_fraction;	// millionths of a frame since the last full second
};


#endif	// INCLUDED_RTC72421_H
