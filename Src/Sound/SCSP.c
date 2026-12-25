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
 * SCSP.c
 *
 * SCSP (Sega Custom Sound Processor) emulation: 32 slots that play PCM from
 * the sound RAM or modulate each other (FM), with an envelope generator and
 * two low frequency oscillators each, and a DSP for effects. By ElSemi, with
 * the changes of the MAME conversion by Paul Prosser (code by R. Belmont and
 * ElSemi): timers, envelopes, FM and the DSP.
 *
 * The chips drive the 68K of the sound board: it runs for the 256 cycles of a
 * sample after each one.
 *
 * The MIDI input buffer is larger than the chip's own, which has 4 bytes: the
 * main board sends what it has for a frame at once.
 *
 * The save state's layout is that of the variables below. It is kept as it is,
 * members that are not used any more included.
 */

#include <math.h>
#include <string.h>

#include <retro_atomic.h>
#include <retro_inline.h>

#include "SCSP.h"
#include "CPU/68K/68K.h"
#include "OSD/Logger.h"

#define ICLIP16(x) (((x)<-32768)?-32768:(((x)>32767)?32767:(x)))
#define ICLIP18(x) (((x)<-131072)?-131072:(((x)>131071)?131071:(x)))

#define MIDI_STACK_SIZE      0x100
#define MIDI_STACK_SIZE_MASK (MIDI_STACK_SIZE-1)

#define SHIFT     12
#define FIX(v)    ((UINT32) ((float) (1<<SHIFT)*(v)))
#define EG_SHIFT  16
#define LFO_SHIFT 8
#define LFIX(v)   ((unsigned int) ((float) (1<<LFO_SHIFT)*(v)))
/* Decibels to amplitude */
#define DB(v)     LFIX(pow(10.0,(v)*(1.0/20.0)))
/* Visual Studio has it since 2013 */
#if defined(_MSC_VER) && _MSC_VER < 1800
#define exp2(v)   pow(2.0,(v))
#endif
/* Cents to step increment */
#define CENTS(v)  LFIX(exp2((v)*(1.0/1200.0)))

/* 68K clocked at 11.2896MHz (45.1584MHz OSC / 4), which is 256 cycles/sample */
#define CYCLES_PER_SAMPLE (11289600 / 44100)

/* Slot registers */
#define KEYONEX(slot)   ((slot->data[0x0] >> 0x0) & 0x1000)
#define KEYONB(slot)    ((slot->data[0x0] >> 0x0) & 0x0800)
#define SBCTL(slot)     ((slot->data[0x0] >> 0x9) & 0x0003)
#define SSCTL(slot)     ((slot->data[0x0] >> 0x7) & 0x0003)
#define LPCTL(slot)     ((slot->data[0x0] >> 0x5) & 0x0003)
#define PCM8B(slot)     ((slot->data[0x0] >> 0x0) & 0x0010)
#define SA(slot)        (((slot->data[0x0] & 0xF) << 16) | (slot->data[0x1]))
#define LSA(slot)       (slot->data[0x2])
#define LEA(slot)       (slot->data[0x3])
#define D2R(slot)       ((slot->data[0x4] >> 0xB) & 0x001F)
#define D1R(slot)       ((slot->data[0x4] >> 0x6) & 0x001F)
#define EGHOLD(slot)    ((slot->data[0x4] >> 0x0) & 0x0020)
#define AR(slot)        ((slot->data[0x4] >> 0x0) & 0x001F)
#define LPSLNK(slot)    ((slot->data[0x5] >> 0x0) & 0x4000)
#define KRS(slot)       ((slot->data[0x5] >> 0xA) & 0x000F)
#define DL(slot)        ((slot->data[0x5] >> 0x5) & 0x001F)
#define RR(slot)        ((slot->data[0x5] >> 0x0) & 0x001F)
#define STWINH(slot)    ((slot->data[0x6] >> 0x0) & 0x0200)
#define SDIR(slot)      ((slot->data[0x6] >> 0x0) & 0x0100)
#define TL(slot)        ((slot->data[0x6] >> 0x0) & 0x00FF)
/* The lowest bit of MDL is left out: the modulation is too deep with it */
#define MDL(slot)       ((slot->data[0x7] >> 0xC) & 0x001E)
#define MDXSL(slot)     ((slot->data[0x7] >> 0x6) & 0x003F)
#define MDYSL(slot)     ((slot->data[0x7] >> 0x0) & 0x003F)
#define OCT(slot)       ((slot->data[0x8] >> 0xB) & 0x000F)
#define FNS(slot)       ((slot->data[0x8] >> 0x0) & 0x03FF)
#define LFORE(slot)     ((slot->data[0x9] >> 0x0) & 0x8000)
#define LFOF(slot)      ((slot->data[0x9] >> 0xA) & 0x001F)
#define PLFOWS(slot)    ((slot->data[0x9] >> 0x8) & 0x0003)
#define PLFOS(slot)     ((slot->data[0x9] >> 0x5) & 0x0007)
#define ALFOWS(slot)    ((slot->data[0x9] >> 0x3) & 0x0003)
#define ALFOS(slot)     ((slot->data[0x9] >> 0x0) & 0x0007)
#define ISEL(slot)      ((slot->data[0xA] >> 0x3) & 0x000F)
#define IMXL(slot)      ((slot->data[0xA] >> 0x0) & 0x0007)
#define DISDL(slot)     ((slot->data[0xB] >> 0xD) & 0x0007)
#define DIPAN(slot)     ((slot->data[0xB] >> 0x8) & 0x001F)
#define EFSDL(slot)     ((slot->data[0xB] >> 0x5) & 0x0007)
#define EFPAN(slot)     ((slot->data[0xB] >> 0x0) & 0x001F)

/* Common registers */
#define DAC18B(scsp)    ((scsp->data[0]>>0x0)&0x0100)
#define RBL(scsp)       ((scsp->data[1]>>0x7)&0x0003)
#define RBP(scsp)       ((scsp->data[1]>>0x0)&0x007F)
#define SCILV0(scsp)    ((scsp->data[0x24/2]>>0x0)&0xff)
#define SCILV1(scsp)    ((scsp->data[0x26/2]>>0x0)&0xff)
#define SCILV2(scsp)    ((scsp->data[0x28/2]>>0x0)&0xff)

/* Interrupt sources */
#define SCIMID 3
#define SCITMA 6
#define SCITMB 7

/* What a step of the DSP program does */
enum
{
	DSP_IN_MEMS		= 1 << 0,	/* input is read and comes from MEMS, MIXS or EXTS */
	DSP_IN_MIXS		= 1 << 1,
	DSP_IN_EXTS		= 1 << 2,
	DSP_IN_MEMVAL	= 1 << 3,	/* input is the value written by IWT in this step */
	DSP_IWT			= 1 << 4,
	DSP_B_ACC		= 1 << 5,
	DSP_B_TEMP		= 1 << 6,
	DSP_B_NEG		= 1 << 7,
	DSP_X_INPUTS	= 1 << 8,
	DSP_Y_COEF		= 1 << 9,
	DSP_Y_HI		= 1 << 10,
	DSP_Y_LO		= 1 << 11,
	DSP_YRL			= 1 << 12,
	DSP_SHIFTED		= 1 << 13,	/* shifter output is used */
	DSP_TWT			= 1 << 14,
	DSP_FRCL		= 1 << 15,
	DSP_MRD			= 1 << 16,
	DSP_MWT			= 1 << 17,
	DSP_TABLE		= 1 << 18,
	DSP_ADREB		= 1 << 19,
	DSP_NXADR		= 1 << 20,
	DSP_NOFL		= 1 << 21,
	DSP_ADRL		= 1 << 22,
	DSP_EWT			= 1 << 23
};

/* One microprogram step (MPRO), decoded */
struct _SCSPDSP_STEP
{
	UINT32 Flags;
	UINT8 TRA;
	UINT8 TWA;
	UINT8 IRA;	/* index in the input array selected by Flags */
	UINT8 IWA;
	UINT8 COEF;
	UINT8 MASA;
	UINT8 EWA;
	UINT8 SFT;
};

struct _SCSPDSP
{
	UINT16 *SCSPRAM;
	unsigned int RBP;	/* ring buffer pointer */
	unsigned int RBL;	/* delay RAM (ring buffer) size in words */
	unsigned int DEC;
	int LastStep;
	int NumSteps;		/* steps to run */

	INT32 TEMP[128];	/* 24 bit signed */
	INT32 MEMS[32];		/* 24 bit signed */
	INT32 MIXS[16];		/* input from the slots, 20 bit signed */

	/* MPRO up to LastStep, rebuilt by the next SCSPDSP_Step() when not valid */
	struct _SCSPDSP_STEP Steps[128];

	INT16 COEF[64];		/* 16 bit signed */
	UINT16 MADRS[32];	/* offsets (in words), 16 bit */
	UINT16 MPRO[128*4];	/* 128 steps of 64 bits */
	INT16 EXTS[2];		/* external inputs, 16 bit signed */
	INT16 EFREG[16];	/* output, 16 bit signed */

	bool Stopped;
	bool StepsAbort;	/* an invalid input selection follows, it ends the sample early */
	bool StepsValid;	/* has to be cleared when MPRO or LastStep change */
};

struct _LFO
{
	int *table;
	int *scale;
	UINT32 phase_step;
	unsigned short phase;
};

typedef enum {ATTACK,DECAY1,DECAY2,RELEASE} _STATE;

struct _EG
{
	int volume;
	_STATE state;
	int step;
	/* steps of the phases */
	int AR;		/* attack */
	int D1R;	/* decay 1 */
	int D2R;	/* decay 2 */
	int RR;		/* release */

	int DL;		/* decay level */
	UINT8 EGHOLD;
	UINT8 LPLINK;
};

struct _SLOT
{
	struct _LFO PLFO;	/* pitch LFO */
	struct _LFO ALFO;	/* amplitude LFO */
	struct _EG EG;
	UINT32 start;		/* of the samples in the sound RAM */
	UINT32 cur_addr;
	UINT32 nxt_addr;	/* current play address (20.12) */
	UINT32 step;		/* pitch step (20.12) */
	int slot;
	union
	{
		UINT16 data[0x10];	/* only 0x1a bytes used */
		UINT8 datab[0x20];
	};
	signed short Prev;
	UINT8 active;		/* this slot is currently playing */
	UINT8 Back;

	/* What the registers come down to for every sample, see SCSP_DecodeSlot() */
	UINT8 Flags;
	UINT8 Input;		/* of the DSP that it is sent to */
	UINT16 Left, Right;	/* levels */
	UINT16 Send;
	UINT16 Stack;
};

/* Flags of a slot */
enum
{
	SLOT_SILENT		= 1 << 0,	/* not a source of samples that there is here */
	SLOT_PLFO		= 1 << 1,
	SLOT_ALFO		= 1 << 2,
	SLOT_MODULATED	= 1 << 3,
	SLOT_8BIT		= 1 << 4,
	SLOT_DIRECT		= 1 << 5,	/* without envelope and level */
	SLOT_STACK		= 1 << 6,	/* goes to the sound stack */
	SLOT_INVERTED	= 1 << 7	/* in one way or both */
};

/* An output of the DSP that is heard */
struct _RETURN
{
	UINT16 Left, Right;	/* levels */
	int Output;
};

struct _SCSP
{
	unsigned char *SCSPRAM;
	struct _SCSPDSP DSP;
	struct _SLOT Slots[32];
	union
	{
		UINT16 data[0x30/2];
		UINT8 datab[0x30];
	};
	signed short RINGBUF[64];
	unsigned char BUFPTR;
	char Master;

	UINT32 Playing;		/* a bit for each active slot */
	UINT32 Changed;		/* and for those with a register written since they were decoded */
	struct _RETURN Returns[16];
	int NumReturns;
};

/* Envelope times in ms */
static const double ARTimes[64] = {100000/*infinity*/,100000/*infinity*/,8100.0,6900.0,6000.0,4800.0,4000.0,3400.0,3000.0,2400.0,2000.0,1700.0,1500.0,
					1200.0,1000.0,860.0,760.0,600.0,500.0,430.0,380.0,300.0,250.0,220.0,190.0,150.0,130.0,110.0,95.0,
					76.0,63.0,55.0,47.0,38.0,31.0,27.0,24.0,19.0,15.0,13.0,12.0,9.4,7.9,6.8,6.0,4.7,3.8,3.4,3.0,2.4,
					2.0,1.8,1.6,1.3,1.1,0.93,0.85,0.65,0.53,0.44,0.40,0.35,0.0,0.0};
static const double DRTimes[64] = {100000/*infinity*/,100000/*infinity*/,118200.0,101300.0,88600.0,70900.0,59100.0,50700.0,44300.0,35500.0,29600.0,25300.0,22200.0,17700.0,
					14800.0,12700.0,11100.0,8900.0,7400.0,6300.0,5500.0,4400.0,3700.0,3200.0,2800.0,2200.0,1800.0,1600.0,1400.0,1100.0,
					920.0,790.0,690.0,550.0,460.0,390.0,340.0,270.0,230.0,200.0,170.0,140.0,110.0,98.0,85.0,68.0,57.0,49.0,43.0,34.0,
					28.0,25.0,22.0,18.0,14.0,12.0,11.0,8.5,7.1,6.1,5.4,4.3,3.6,3.1};
static const float SDLT[8] = { -1000000.0f,-36.0f,-30.0f,-24.0f,-18.0f,-12.0f,-6.0f,0.0f };
static const float LFOFreq[32] =
{
	0.17f,0.19f,0.23f,0.27f,0.34f,0.39f,0.45f,0.55f,0.68f,0.78f,0.92f,1.10f,1.39f,1.60f,1.87f,2.27f,
	2.87f,3.31f,3.92f,4.79f,6.15f,7.18f,8.60f,10.8f,14.4f,17.2f,21.5f,28.7f,43.1f,57.4f,86.1f,172.3f
};
static const float ASCALE[8] = {0.0f,0.4f,0.8f,1.5f,3.0f,6.0f,12.0f,24.0f};
static const float PSCALE[8] = {0.0f,7.0f,13.5f,27.0f,55.0f,112.0f,230.0f,494.0f};

static struct _SCSP SCSPs[MAX_SCSP];
static struct _SCSP *SCSP = SCSPs;	/* the chip of the last register access */

static UINT32 IrqTimA;
static UINT32 IrqTimBC;
static UINT32 IrqMidi;
static unsigned short MCIEB;
static unsigned short MCIPD;

static UINT8 MidiOutStack[16];
static UINT8 MidiOutW, MidiOutR;
static retro_atomic_int_t MidiStack[MIDI_STACK_SIZE];
static UINT8 MidiOutFill;
static UINT8 MidiR;					/* read position, belongs to the sound board's thread */
static UINT8 MidiInUnderruns;		/* reads while the input FIFO was empty, they count against its fill level */
static retro_atomic_int_t MidiW;	/* write position, belongs to the main board's thread */

static int TimPris[3];
static int TimCnt[3];
static int LastDiff;				/* cycles the 68K ran beyond its last sample */

static bool LegacySound;

static INT32 EG_TABLE[0x400];
/* Gain of the left channel by level, pan and send level (TL, PAN << 8, SDL << 13).
 * The right channel's is that of the opposite pan. */
static UINT16 LPANTABLE[0x10000];
#define RPANTABLE(enc) LPANTABLE[(enc) ^ 0x1000]
static int ARTABLE[64], DRTABLE[64];	/* envelope steps (fixed point) */
static int PLFO_TRI[256], PLFO_SQR[256], PLFO_SAW[256], PLFO_NOI[256];
static int ALFO_TRI[256], ALFO_SQR[256], ALFO_SAW[256], ALFO_NOI[256];
static int PSCALES[8][256];
static int ASCALES[8][256];


/******************************************************************************
 DSP
******************************************************************************/

/* 24 bit to the 16 bit floating point format of the delay RAM */
static UINT16 PACK(INT32 val)
{
	int sign = (val >> 23) & 0x1;
	UINT32 temp = ((UINT32)val ^ ((UINT32)val << 1)) & 0xFFFFFF;
	int exponent = 12;

	/* leading zeros of the 24-bit value, up to 12 */
	if (temp & 0xFFF000)
	{
		exponent = 0;
		if (!(temp & 0xFF0000)) { exponent += 8; temp <<= 8; }
		if (!(temp & 0xF00000)) { exponent += 4; temp <<= 4; }
		if (!(temp & 0xC00000)) { exponent += 2; temp <<= 2; }
		if (!(temp & 0x800000)) exponent++;
		val = (INT32)(((UINT32)val << exponent) & 0x3FFFFF);
	}
	else
		val = (INT32)((UINT32)val << 11);
	val >>= 11;
	val &= 0x7FF;
	val |= sign << 15;
	val |= exponent << 11;

	return (UINT16)val;
}

static INT32 UNPACK(UINT16 val)
{
	int sign = (val >> 15) & 0x1;
	int exponent = (val >> 11) & 0xF;
	int mantissa = val & 0x7FF;
	INT32 uval = mantissa << 11;
	if (exponent > 11)
	{
		exponent = 11;
		uval |= sign << 22;
	}
	else
	{
		uval |= (sign ^ 1) << 22;
	}
	uval |= sign << 23;
	uval = (INT32)((UINT32)uval << 8) >> 8;
	uval >>= exponent;

	return uval;
}

static void SCSPDSP_Init(struct _SCSPDSP *DSP)
{
	memset(DSP, 0, sizeof(struct _SCSPDSP));
	DSP->RBL = (8 * 1024);	/* initial RBL is 0 */
	DSP->Stopped = true;
}

static void SCSPDSP_Decode(struct _SCSPDSP *DSP)
{
	int step;

	DSP->StepsAbort = false;
	DSP->StepsValid = true;

	for (step = 0; step < DSP->LastStep; ++step)
	{
		const UINT16 *IPtr = DSP->MPRO + step * 4;
		struct _SCSPDSP_STEP *s = &DSP->Steps[step];
		UINT32 flags = 0;
		UINT32 IRA = (IPtr[1] >> 6) & 0x3F;

		if (IRA > 0x31)
		{
			DSP->StepsAbort = true;
			break;
		}

		s->TRA = (IPtr[0] >> 8) & 0x7F;
		s->TWA = (IPtr[0] >> 0) & 0x7F;
		s->IWA = (IPtr[1] >> 0) & 0x1F;
		s->EWA = (IPtr[2] >> 8) & 0x0F;
		s->SFT = (IPtr[2] >> 4) & 0x03;
		s->COEF = (IPtr[3] >> 9) & 0x3f;
		s->MASA = (IPtr[3] >> 2) & 0x1f;

		if (IPtr[0] & 0x0080) flags |= DSP_TWT;
		if (IPtr[1] & 0x8000) flags |= DSP_X_INPUTS;
		if (IPtr[1] & 0x0020) flags |= DSP_IWT;
		if (IPtr[2] & 0x8000) flags |= DSP_TABLE;
		if (IPtr[2] & 0x1000) flags |= DSP_EWT;
		if (IPtr[2] & 0x0080) flags |= DSP_ADRL;
		if (IPtr[2] & 0x0040) flags |= DSP_FRCL;
		if (IPtr[2] & 0x0008) flags |= DSP_YRL;
		if (IPtr[3] & 0x8000) flags |= DSP_NOFL;
		if (IPtr[3] & 0x0002) flags |= DSP_ADREB;
		if (IPtr[3] & 0x0001) flags |= DSP_NXADR;

		if (step & 1)	/* memory is only accessed on odd steps */
		{
			if (IPtr[2] & 0x4000) flags |= DSP_MWT;
			if (IPtr[2] & 0x2000) flags |= DSP_MRD;
		}

		if (!(IPtr[2] & 0x0002))	/* ZERO */
		{
			flags |= (IPtr[2] & 0x0001) ? DSP_B_ACC : DSP_B_TEMP;
			if (IPtr[2] & 0x0004) flags |= DSP_B_NEG;
		}

		switch ((IPtr[1] >> 13) & 0x03)		/* YSEL */
		{
		case 1: flags |= DSP_Y_COEF; break;
		case 2: flags |= DSP_Y_HI; break;
		case 3: flags |= DSP_Y_LO; break;
		}

		if ((flags & (DSP_X_INPUTS | DSP_YRL)) || ((flags & DSP_ADRL) && s->SFT != 3))
		{
			if ((flags & DSP_IWT) && IRA == s->IWA)
				flags |= DSP_IN_MEMVAL;
			else if (IRA <= 0x1f)
				flags |= DSP_IN_MEMS;
			else if (IRA <= 0x2F)
				flags |= DSP_IN_MIXS;
			else
				flags |= DSP_IN_EXTS;
		}
		s->IRA = IRA & ((IRA & 0x20) ? 0x0F : 0x1F);

		if ((flags & (DSP_TWT | DSP_FRCL | DSP_MWT | DSP_EWT)) || ((flags & DSP_ADRL) && s->SFT == 3))
			flags |= DSP_SHIFTED;

		s->Flags = flags;
	}

	DSP->NumSteps = step;
}

/* Runs the program for a sample */
static void SCSPDSP_Step(struct _SCSPDSP *DSP)
{
	INT32 ACC = 0;			/* 26 bit */
	INT32 SHIFTED = 0;		/* 24 bit */
	INT32 INPUTS = 0;		/* 24 bit */
	INT32 MEMVAL = 0;
	INT32 FRC_REG = 0;		/* 13 bit */
	INT32 Y_REG = 0;		/* 24 bit */
	UINT32 ADRS_REG = 0;	/* 13 bit */
	const struct _SCSPDSP_STEP *s, *end;
	UINT16 *RAM;
	UINT32 DEC, ringMask, ringBase;

	if (DSP->Stopped)
		return;

	if (!DSP->StepsValid)
		SCSPDSP_Decode(DSP);

	/* None of these change while the program runs */
	RAM = DSP->SCSPRAM;
	DEC = DSP->DEC;
	ringMask = DSP->RBL - 1;
	ringBase = DSP->RBP << 12;

	memset(DSP->EFREG, 0, 2 * 16);

	/* operations are done at 24 bit precision */
	for (s = DSP->Steps, end = s + DSP->NumSteps; s != end; ++s)
	{
		const UINT32 flags = s->Flags;
		INT32 B, X, Y;

		if (flags & DSP_IN_MEMS)
			INPUTS = (INT32)((UINT32)DSP->MEMS[s->IRA] << 8) >> 8;
		else if (flags & DSP_IN_MIXS)
			INPUTS = (INT32)((UINT32)DSP->MIXS[s->IRA] << 12) >> 8;	/* MIXS is 20 bit */
		else if (flags & DSP_IN_EXTS)
			INPUTS = DSP->EXTS[s->IRA] * 256;	/* EXTS is 16 bit */
		else if (flags & DSP_IN_MEMVAL)
			INPUTS = MEMVAL;

		if (flags & DSP_IWT)
			DSP->MEMS[s->IWA] = MEMVAL;	/* MEMVAL was selected in previous MRD */

		X = (INT32)((UINT32)DSP->TEMP[(s->TRA + DEC) & 0x7F] << 8) >> 8;

		B = (flags & DSP_B_ACC) ? ACC : (flags & DSP_B_TEMP) ? X : 0;
		if (flags & DSP_B_NEG)
			B = 0 - B;

		if (flags & DSP_X_INPUTS)
			X = INPUTS;

		if (flags & DSP_Y_COEF)
			Y = DSP->COEF[s->COEF] >> 3;	/* COEF is 16 bits */
		else if (flags & DSP_Y_HI)
			Y = (Y_REG >> 11) & 0x1FFF;
		else if (flags & DSP_Y_LO)
			Y = (Y_REG >> 4) & 0x0FFF;
		else
			Y = FRC_REG;
		Y = (INT32)((UINT32)Y << 19) >> 19;

		if (flags & DSP_YRL)
			Y_REG = INPUTS;

		if (flags & DSP_SHIFTED)
		{
			SHIFTED = (s->SFT == 1 || s->SFT == 2) ? (INT32)((UINT32)ACC << 1) : ACC;
			if (s->SFT & 2)
				SHIFTED = (INT32)((UINT32)SHIFTED << 8) >> 8;
			else if (SHIFTED > 0x007FFFFF)
				SHIFTED = 0x007FFFFF;
			else if (SHIFTED < -0x00800000)
				SHIFTED = -0x00800000;
		}

		ACC = (INT32)(((INT64)X * (INT64)Y) >> 12) + B;

		if (flags & DSP_TWT)
			DSP->TEMP[(s->TWA + DEC) & 0x7F] = SHIFTED;

		if (flags & DSP_FRCL)
			FRC_REG = (s->SFT == 3) ? SHIFTED & 0x0FFF : (SHIFTED >> 11) & 0x1FFF;

		if (flags & (DSP_MRD | DSP_MWT))
		{
			UINT32 ADDR = DSP->MADRS[s->MASA];

			if (flags & DSP_ADREB)
				ADDR += ADRS_REG & 0x0FFF;
			if (flags & DSP_NXADR)
				ADDR++;
			if (flags & DSP_TABLE)
				ADDR &= 0xFFFF;
			else
				ADDR = (ADDR + DEC) & ringMask;
			ADDR += ringBase;
			if (ADDR > 0x7ffff) ADDR = 0;

			if (flags & DSP_MRD)
				MEMVAL = (flags & DSP_NOFL) ? RAM[ADDR] << 8 : UNPACK(RAM[ADDR]);
			if (flags & DSP_MWT)
				RAM[ADDR] = (flags & DSP_NOFL) ? SHIFTED >> 8 : PACK(SHIFTED);
		}

		if (flags & DSP_ADRL)
			ADRS_REG = (s->SFT == 3) ? (SHIFTED >> 12) & 0xFFF : (INPUTS >> 16);

		if (flags & DSP_EWT)
			DSP->EFREG[s->EWA] += SHIFTED >> 8;
	}

	if (DSP->StepsAbort)
		return;

	--DSP->DEC;
	memset(DSP->MIXS, 0, 4 * 16);
}

static void SCSPDSP_Start(struct _SCSPDSP *DSP)
{
	int i;
	DSP->Stopped = false;
	for (i = 127; i >= 0; --i)
	{
		UINT16 *IPtr = DSP->MPRO + i * 4;

		if (IPtr[0] != 0 || IPtr[1] != 0 || IPtr[2] != 0 || IPtr[3] != 0)
			break;
	}
	DSP->LastStep = i + 1;
	DSP->StepsValid = false;
}


/******************************************************************************
 Low Frequency Oscillators
******************************************************************************/

static void LFO_Init(void)
{
	UINT32 lfsr = 1;	/* the noise is the same wherever and whenever it is made */
	int i, s, n;
	for (i = 0; i < 256; ++i)
	{
		int a, p;

		/* saw */
		a = 255 - i;
		if (i < 128)
			p = i;
		else
			p = i - 256;
		ALFO_SAW[i] = a;
		PLFO_SAW[i] = p;

		/* square */
		if (i < 128)
		{
			a = 255;
			p = 127;
		}
		else
		{
			a = 0;
			p = -128;
		}
		ALFO_SQR[i] = a;
		PLFO_SQR[i] = p;

		/* triangle */
		if (i < 128)
			a = 255 - (i * 2);
		else
			a = (i * 2) - 256;
		if (i < 64)
			p = i * 2;
		else if (i < 128)
			p = 255 - i * 2;
		else if (i < 192)
			p = 256 - i * 2;
		else
			p = i * 2 - 511;
		ALFO_TRI[i] = a;
		PLFO_TRI[i] = p;

		/* noise */
		for (n = 0; n < 8; ++n)
			lfsr = (lfsr >> 1) | ((((lfsr >> 5) ^ lfsr) & 1) << 16);
		a = lfsr & 0xff;
		p = a ? 128 - a : 127;
		ALFO_NOI[i] = a;
		PLFO_NOI[i] = p;
	}

	for (s = 0; s < 8; ++s)
	{
		float limit = PSCALE[s];
		for (i = -128; i < 128; ++i)
		{
			PSCALES[s][i + 128] = CENTS(((limit*(double)i) / 128.0));
		}
		limit = -ASCALE[s];
		for (i = 0; i < 256; ++i)
		{
			ASCALES[s][i] = DB(((limit*(double)i) / 256.0));
		}
	}
}

static INLINE signed int PLFO_Step(struct _LFO *LFO)
{
	int p;
	LFO->phase += LFO->phase_step;
	p = LFO->table[LFO->phase >> LFO_SHIFT];
	p = LFO->scale[p + 128];
	return p << (SHIFT - LFO_SHIFT);
}

static INLINE signed int ALFO_Step(struct _LFO *LFO)
{
	int p;
	LFO->phase += LFO->phase_step;
	p = LFO->table[LFO->phase >> LFO_SHIFT];
	p = LFO->scale[p];
	return p << (SHIFT - LFO_SHIFT);
}

static void LFO_ComputeStep(struct _LFO *LFO, UINT32 LFOF, UINT32 LFOWS, UINT32 LFOS, int ALFO)
{
	float step = (float)LFOFreq[LFOF] * 256.0f / 44100.0f;
	LFO->phase_step = (unsigned int)((float)(1 << LFO_SHIFT)*step);
	if (ALFO)
	{
		switch (LFOWS)
		{
		case 0: LFO->table = ALFO_SAW; break;
		case 1: LFO->table = ALFO_SQR; break;
		case 2: LFO->table = ALFO_TRI; break;
		case 3: LFO->table = ALFO_NOI; break;
		}
		LFO->scale = ASCALES[LFOS];
	}
	else
	{
		switch (LFOWS)
		{
		case 0: LFO->table = PLFO_SAW; break;
		case 1: LFO->table = PLFO_SQR; break;
		case 2: LFO->table = PLFO_TRI; break;
		case 3: LFO->table = PLFO_NOI; break;
		}
		LFO->scale = PSCALES[LFOS];
	}
}


/******************************************************************************
 Interrupts and Timers
******************************************************************************/

/* The level of an interrupt source: its bit in each of the three SCILV registers */
static unsigned char DecodeSCI(unsigned char irq)
{
	unsigned char SCI=0;
	unsigned char v;
	v=(SCILV0((SCSP))&(1<<irq))?1:0;
	SCI|=v;
	v=(SCILV1((SCSP))&(1<<irq))?1:0;
	SCI|=v<<1;
	v=(SCILV2((SCSP))&(1<<irq))?1:0;
	SCI|=v<<2;
	return SCI;
}

static void CheckPendingIRQ(void)
{
	UINT32 pend=SCSPs->data[0x20/2];
	UINT32 en=SCSPs->data[0x1e/2];
	unsigned int irqLevel = 0;

	if(MidiR != retro_atomic_load_acquire_int(&MidiW))
	{
		SCSPs->data[0x20 / 2] |= 8;
		pend |= 8;
	}

	if (pend & en & 0x40)
		irqLevel = IrqTimA;
	if (pend & en & 0x80)
		irqLevel = (IrqTimBC > irqLevel) ? IrqTimBC : irqLevel;
	if (pend & en & 0x100)
		irqLevel = (IrqTimBC > irqLevel) ? IrqTimBC : irqLevel;
	if (pend & en & 0x8)
	{
		irqLevel = (IrqMidi > irqLevel) ? IrqMidi : irqLevel;
		SCSPs->data[0x20 / 2] &= ~8;
	}

	/* The SCSP arbitrates between its interrupts */
	M68KSetIRQ(irqLevel);
}

static void SCSP_TimersAddTicks(int ticks)
{
	if (TimCnt[0] <= 0xff00)
	{
		TimCnt[0] += ticks << (8 - ((SCSPs->data[0x18 / 2] >> 8) & 0x7));
		if (TimCnt[0] > 0xFF00)
		{
			TimCnt[0] = 0xFFFF;
			SCSPs->data[0x20 / 2] |= 0x40;
		}
		SCSPs->data[0x18 / 2] &= 0xff00;
		SCSPs->data[0x18 / 2] |= TimCnt[0] >> 8;
	}

	if (TimCnt[1] <= 0xff00)
	{
		TimCnt[1] += ticks << (8 - ((SCSPs->data[0x1a / 2] >> 8) & 0x7));
		if (TimCnt[1] > 0xFF00)
		{
			TimCnt[1] = 0xFFFF;
			SCSPs->data[0x20 / 2] |= 0x80;
		}
		SCSPs->data[0x1a / 2] &= 0xff00;
		SCSPs->data[0x1a / 2] |= TimCnt[1] >> 8;
	}

	if (TimCnt[2] <= 0xff00)
	{
		TimCnt[2] += ticks << (8 - ((SCSPs->data[0x1c / 2] >> 8) & 0x7));
		if (TimCnt[2] > 0xFF00)
		{
			TimCnt[2] = 0xFFFF;
			SCSPs->data[0x20 / 2] |= 0x100;
		}
		SCSPs->data[0x1c / 2] &= 0xff00;
		SCSPs->data[0x1c / 2] |= TimCnt[2] >> 8;
	}
}


/******************************************************************************
 Slots
******************************************************************************/

static int Get_AR(int base,int R)
{
	int Rate=base+(R<<1);
	if(Rate>63)	Rate=63;
	if(Rate<0) Rate=0;
	return ARTABLE[Rate];
}

static int Get_DR(int base,int R)
{
	int Rate=base+(R<<1);
	if(Rate>63)	Rate=63;
	if(Rate<0) Rate=0;
	return DRTABLE[Rate];
}

static void Compute_EG(struct _SLOT *slot)
{
	int octave = (OCT(slot) ^ 8) - 8;
	int rate;
	if (KRS(slot) != 0xf)
		rate = octave + 2 * KRS(slot) + ((FNS(slot) >> 9) & 1);
	else
		rate = 0;

	slot->EG.volume = 0x17F << EG_SHIFT;
	slot->EG.AR = Get_AR(rate, AR(slot));
	slot->EG.D1R = Get_DR(rate, D1R(slot));
	slot->EG.D2R = Get_DR(rate, D2R(slot));
	slot->EG.RR = Get_DR(rate, RR(slot));
	slot->EG.DL = 0x1f - DL(slot);
	slot->EG.EGHOLD = EGHOLD(slot);
}

/* SCSP_UpdateChip() takes a slot that is not active any more out of those that play */
static void SCSP_StopSlot(struct _SLOT *slot,int keyoff)
{
	if(keyoff)
		slot->EG.state=RELEASE;
	else
		slot->active=0;
	slot->data[0]&=~0x800;
}

static int EG_Update(struct _SLOT *slot)
{
	switch (slot->EG.state)
	{
	case ATTACK:
		slot->EG.volume += slot->EG.AR;
		if (slot->EG.volume >= (0x3ff << EG_SHIFT))
		{
			if (!LPSLNK(slot))
			{
				slot->EG.state = DECAY1;
				if (slot->EG.D1R >= (1024 << EG_SHIFT))	/* skip decay 1, go directly to decay 2 */
					slot->EG.state = DECAY2;
			}
			slot->EG.volume = 0x3ff << EG_SHIFT;
		}
		if (slot->EG.EGHOLD)
			return 0x3ff << (SHIFT - 10);
		break;
	case DECAY1:
		slot->EG.volume -= slot->EG.D1R;
		if (slot->EG.volume <= 0)
			slot->EG.volume = 0;
		if (slot->EG.volume >> (EG_SHIFT + 5) <= slot->EG.DL)
			slot->EG.state = DECAY2;
		break;
	case DECAY2:
		if (D2R(slot) == 0)
			return (slot->EG.volume >> EG_SHIFT) << (SHIFT - 10);
		slot->EG.volume -= slot->EG.D2R;
		if (slot->EG.volume <= 0)
			slot->EG.volume = 0;
		break;
	case RELEASE:
		slot->EG.volume -= slot->EG.RR;
		if (slot->EG.volume <= 0)
		{
			slot->EG.volume = 0;
			SCSP_StopSlot(slot, 0);
		}
		break;
	default:
		return 1 << SHIFT;
	}
	return (slot->EG.volume >> EG_SHIFT) << (SHIFT - 10);
}

static UINT32 SCSP_Step(struct _SLOT *slot)
{
	int octave = (OCT(slot) ^ 8) - 8 + SHIFT - 10;
	UINT32 Fn = FNS(slot) + (1 << 10);
	if (octave >= 0)
		Fn <<= octave;
	else
		Fn >>= -octave;
	return Fn;
}

static void Compute_LFO(struct _SLOT *slot)
{
	if(PLFOS(slot)!=0)
		LFO_ComputeStep(&(slot->PLFO),LFOF(slot),PLFOWS(slot),PLFOS(slot),0);
	if(ALFOS(slot)!=0)
		LFO_ComputeStep(&(slot->ALFO),LFOF(slot),ALFOWS(slot),ALFOS(slot),1);
}

static void SCSP_StartSlot(struct _SCSP *chip, struct _SLOT *slot)
{
	UINT32 start_offset;

	chip->Playing |= (UINT32)1 << (slot - chip->Slots);
	slot->active = 1;
	slot->Back = 0;
	slot->nxt_addr = 1 << SHIFT;
	slot->cur_addr = 0;
	start_offset = PCM8B(slot) ? SA(slot) : SA(slot) & 0xFFFFE;	/* 16 bit samples are word aligned */
	slot->step = SCSP_Step(slot);
	slot->start = start_offset;
	Compute_EG(slot);
	slot->EG.state = ATTACK;
	slot->EG.volume = 0x17F << EG_SHIFT;
	slot->Prev = 0;
	Compute_LFO(slot);
}

/* Where a play address goes on when it has reached the loop's end or start. @pos: its whole part */
static INLINE UINT32 SCSP_LoopAddress(struct _SLOT *slot, UINT32 pos, UINT32 addr)
{
	UINT32 rem_addr;

	switch (LPCTL(slot))
	{
	case 0:	/* no loop */
		if (pos >= LSA(slot) && pos >= LEA(slot))
			SCSP_StopSlot(slot, 0);
		break;
	case 1:	/* normal loop */
		if (pos >= LEA(slot))
		{
			rem_addr = addr - (LEA(slot) << SHIFT);
			addr = (LSA(slot) << SHIFT) + rem_addr;
		}
		break;
	case 2:	/* reverse loop */
		if ((pos >= LSA(slot)) && !(slot->Back))
		{
			rem_addr = addr - (LSA(slot) << SHIFT);
			addr = (LEA(slot) << SHIFT) - rem_addr;
			slot->Back = 1;
		}
		else if ((pos < LSA(slot) || (addr & 0x80000000)) && slot->Back)
		{
			rem_addr = (LSA(slot) << SHIFT) - addr;
			addr = (LEA(slot) << SHIFT) - rem_addr;
		}
		break;
	case 3:	/* ping-pong */
		if (pos >= LEA(slot))	/* reached end, reverse till start */
		{
			rem_addr = addr - (LEA(slot) << SHIFT);
			addr = (LEA(slot) << SHIFT) - rem_addr;
			slot->Back = 1;
		}
		else if ((pos < LSA(slot) || (addr & 0x80000000)) && slot->Back)	/* reached start or negative */
		{
			rem_addr = (LSA(slot) << SHIFT) - addr;
			addr = (LSA(slot) << SHIFT) + rem_addr;
			slot->Back = 0;
		}
		break;
	}
	return addr;
}

/* Everything about a slot that only changes with its registers */
static void SCSP_DecodeSlot(struct _SLOT *slot)
{
	const unsigned level = TL(slot);
	const unsigned out   = level | (DIPAN(slot) << 0x8) | (DISDL(slot) << 0xd);

	slot->Flags = (UINT8)((SSCTL(slot) ? SLOT_SILENT : 0)
		| (PLFOS(slot) ? SLOT_PLFO : 0)
		| (ALFOS(slot) ? SLOT_ALFO : 0)
		| (MDL(slot) || MDXSL(slot) || MDYSL(slot) ? SLOT_MODULATED : 0)
		| (PCM8B(slot) ? SLOT_8BIT : 0)
		| (SDIR(slot) ? SLOT_DIRECT : 0)
		| (STWINH(slot) ? 0 : SLOT_STACK)
		| (SBCTL(slot) ? SLOT_INVERTED : 0));
	slot->Input = (UINT8)ISEL(slot);
	slot->Left  = LPANTABLE[out];
	slot->Right = RPANTABLE(out);
	slot->Send  = LPANTABLE[level | (IMXL(slot) << 0xd)];
	slot->Stack = LPANTABLE[(SDIR(slot) ? 0 : level) | (0x7 << 0xd)];
}

/* For the slots of a chip that were written to, and with them the levels of the DSP's outputs */
static void SCSP_DecodeSlots(struct _SCSP *chip)
{
	/* The send level has a mapping of its own with the legacy DSP */
	const int sdlShift = LegacySound ? 0xe : 0xd;
	int sl;

	for (sl = 0; sl < 32; ++sl)
		if ((chip->Changed >> sl) & 1)
			SCSP_DecodeSlot(&chip->Slots[sl]);

	chip->NumReturns = 0;
	for (sl = 0; sl < 16; ++sl)
	{
		struct _SLOT *slot = chip->Slots + sl;

		if (EFSDL(slot))
		{
			UINT16 Enc = ((EFPAN(slot)) << 0x8) | ((EFSDL(slot)) << sdlShift);
			struct _RETURN *ret = &chip->Returns[chip->NumReturns++];

			ret->Left   = LPANTABLE[Enc];
			ret->Right  = RPANTABLE(Enc);
			ret->Output = sl;
		}
	}
	chip->Changed = 0;
}

/* A sample of a slot, before its level and panning. It goes to the chip's sound stack, too. */
/* @stack: where that is for this slot */
static INLINE signed int SCSP_UpdateSlot(struct _SCSP *chip, struct _SLOT *slot, unsigned stack)
{
	const unsigned flags = slot->Flags;
	signed int sample;
	int step = slot->step;
	UINT32 addr1, addr2;
	UINT32 cur_addr = slot->cur_addr;
	UINT32 nxt_addr = slot->nxt_addr;

	if (flags & SLOT_SILENT)
		return 0;

	if (flags & SLOT_PLFO)
	{
		step = (int)(((INT64)step * PLFO_Step(&(slot->PLFO))) >> SHIFT);
	}

	if (flags & SLOT_8BIT) {
		addr1 = cur_addr >> SHIFT;
		addr2 = nxt_addr >> SHIFT;
	}
	else {
		addr1 = (cur_addr >> (SHIFT - 1)) & 0x7fffe;
		addr2 = (nxt_addr >> (SHIFT - 1)) & 0x7fffe;
	}

	if (flags & SLOT_MODULATED)
	{
		/* The slots of a chip modulate each other through its own sound stack */
		signed int smp = (chip->RINGBUF[(stack + MDXSL(slot)) & 63] + chip->RINGBUF[(stack + MDYSL(slot)) & 63]) / 2;
		smp *= 1 << 0xA;	/* associate cycle with 1024 */
		/* for MDL=0xF the sample range corresponds to +/- 64 pi (32=2^5 cycles) */
		smp >>= 0x18 - MDL(slot);
		if (!(flags & SLOT_8BIT)) smp *= 2;
		addr1 += smp; addr2 += smp;
		if (!(flags & SLOT_8BIT))
		{
			addr1 &= 0x7fffe; addr2 &= 0x7fffe;
		}
		else
		{
			addr1 &= 0x7ffff; addr2 &= 0x7ffff;
		}
	}

	if (flags & SLOT_8BIT)	/* 8 bit signed */
	{
		/* The address wraps around in the 1 MB of sound RAM */
		signed char p1 = (signed char) chip->SCSPRAM[((slot->start + addr1) & 0xFFFFF) ^ 1];
		signed char p2 = (signed char) chip->SCSPRAM[((slot->start + addr2) & 0xFFFFF) ^ 1];
		int s;
		signed int fpart = cur_addr&((1 << SHIFT) - 1);
		s = (int)(p1 * 256)*((1 << SHIFT) - fpart) + (int)(p2 * 256)*fpart;
		sample = (s >> SHIFT);
	}
	else	/* 16 bit signed */
	{
		signed short p1, p2;
		int s;
		signed int fpart = cur_addr&((1 << SHIFT) - 1);
		memcpy(&p1, &chip->SCSPRAM[(slot->start + addr1) & 0xFFFFE], sizeof(p1));
		memcpy(&p2, &chip->SCSPRAM[(slot->start + addr2) & 0xFFFFE], sizeof(p2));
		s = (int)(p1)*((1 << (SHIFT)) - fpart) + (int)(p2)*fpart;
		sample = (s >> (SHIFT));
	}

	if (flags & SLOT_INVERTED)
	{
		if (SBCTL(slot) & 0x1)
			sample ^= 0x7FFF;
		if (SBCTL(slot) & 0x2)
			sample = (INT16)(sample ^ 0x8000);
	}

	if (slot->Back)
		cur_addr -= step;
	else
		cur_addr += step;
	nxt_addr = cur_addr + (1 << SHIFT);

	addr1 = cur_addr >> SHIFT;
	addr2 = nxt_addr >> SHIFT;

	if (addr1 >= LSA(slot) && !(slot->Back))
	{
		if (LPSLNK(slot) && slot->EG.state == ATTACK)
			slot->EG.state = DECAY1;
	}

	slot->cur_addr = SCSP_LoopAddress(slot, addr1, cur_addr);
	slot->nxt_addr = SCSP_LoopAddress(slot, addr2, nxt_addr);

	if (!(flags & SLOT_DIRECT))
	{
		if (flags & SLOT_ALFO)
		{
			sample = sample * ALFO_Step(&(slot->ALFO));
			sample >>= (SHIFT);
		}

		if (slot->EG.state == ATTACK)
			sample = (sample * EG_Update(slot)) >> SHIFT;
		else
			sample = (sample * EG_TABLE[EG_Update(slot) >> (SHIFT - 10)]) >> SHIFT;
	}

	if (flags & SLOT_STACK)
		chip->RINGBUF[stack] = (sample * slot->Stack) >> (SHIFT + 1);

	return sample;
}


/******************************************************************************
 Registers
******************************************************************************/

/* Nothing is connected to the MIDI output, only its state is kept */
static void SCSP_MidiOutW(UINT8 val)
{
	MidiOutStack[MidiOutW & 15]=val;
	MidiOutW=(MidiOutW + 1) & 31;
	++MidiOutFill;
}

static void SCSP_UpdateSlotReg(int s,int r)
{
	struct _SLOT *slot = SCSP->Slots + s;
	int sl;
	switch (r & 0x3f)
	{
	case 0:
	case 1:
		if (KEYONEX(slot))
		{
			for (sl = 0; sl < 32; ++sl)
			{
				struct _SLOT *s2 = SCSP->Slots + sl;
				if (KEYONB(s2) && s2->EG.state == RELEASE)
					SCSP_StartSlot(SCSP, s2);
				if (!KEYONB(s2))
					SCSP_StopSlot(s2, 1);
			}
			slot->data[0] &= ~0x1000;
		}
		break;
	case 0x10:
	case 0x11:
		slot->step = SCSP_Step(slot);
		break;
	case 0xA:
	case 0xB:
		slot->EG.RR = Get_DR(0, RR(slot));
		slot->EG.DL = 0x1f - DL(slot);
		break;
	case 0x12:
	case 0x13:
		Compute_LFO(slot);
		break;
	}
}

static void SCSP_UpdateReg(int reg)
{
	switch(reg&0x3f)
	{
		case 0x0:
		case 0x2:
		case 0x3:
			SCSP->DSP.RBL = (8 * 1024) << RBL(SCSP);	/* 8 / 16 / 32 / 64 kwords */
			SCSP->DSP.RBP = RBP(SCSP);
			break;
		case 0x6:
		case 0x7:
			SCSP_MidiOutW(SCSP->data[0x6/2]&0xff);
			break;
		case 8:
		case 9:
			SCSP->data[0x8 / 2] &= 0xf800;
			break;
		case 0x18:
		case 0x19:
			if(SCSP->Master)
			{
				TimPris[0]=1<<((SCSPs->data[0x18/2]>>8)&0x7);
				TimCnt[0]=((SCSPs->data[0x18/2]&0xfe)<<8);
			}
			break;
		case 0x1a:
		case 0x1b:
			if(SCSP->Master)
			{
				TimPris[1]=1<<((SCSPs->data[0x1A/2]>>8)&0x7);
				TimCnt[1]=((SCSPs->data[0x1A/2]&0xfe)<<8);
			}
			break;
		case 0x1C:
		case 0x1D:
			if(SCSP->Master)
			{
				TimPris[2]=1<<((SCSPs->data[0x1C/2]>>8)&0x7);
				TimCnt[2]=((SCSPs->data[0x1C/2]&0xfe)<<8);
			}
			break;
		case 0x22:	/* SCIRE */
		case 0x23:
			if(SCSP->Master)
			{
				SCSP->data[0x20 / 2] &= ~SCSP->data[0x22 / 2];

				if (TimCnt[0] == 0xffff)
					SCSP->data[0x20 / 2] |= 0x40;
				if (TimCnt[1] == 0xffff)
					SCSP->data[0x20 / 2] |= 0x80;
				if (TimCnt[2] == 0xffff)
					SCSP->data[0x20 / 2] |= 0x100;

				CheckPendingIRQ();
			}
			break;
		case 0x24:
		case 0x25:
		case 0x26:
		case 0x27:
		case 0x28:
		case 0x29:
			if(SCSP->Master)
			{
				IrqTimA=DecodeSCI(SCITMA);
				IrqTimBC=DecodeSCI(SCITMB);
				IrqMidi=DecodeSCI(SCIMID);
			}
			break;
		case 0x2b:
			MCIEB = SCSP->data[0x2a / 2];
			break;
		case 0x2e:
		case 0x2f:
			MCIPD &= ~SCSP->data[0x2e / 2];
			break;
	}
}

/* Registers that are made up when they are read */
static void SCSP_UpdateRegR(int reg)
{
	switch (reg & 0x3f)
	{
	case 4:
	case 5:
	{
		unsigned short v = SCSP->data[0x4 / 2];
		v &= 0xff00;

		v |= (unsigned short)retro_atomic_load_relaxed_int(&MidiStack[MidiR]);
		if (MidiR != retro_atomic_load_acquire_int(&MidiW))
		{
			++MidiR;
			MidiR &= MIDI_STACK_SIZE_MASK;
		}
		else
			++MidiInUnderruns;

		SCSP->data[0x4 / 2] = v;

		CheckPendingIRQ();
	}
	break;
	case 8:
	case 9:
	{
		/*
		 * MSLC     |  CA   |SGC|EG
		 * f e d c b a 9 8 7 6 5 4 3 2 1 0
		 * MSLC is write only, CA, SGC and EG read only.
		 */
		UINT8 MSLC = (SCSP->data[0x8 / 2] >> 11) & 0x1f;
		struct _SLOT *slot = SCSP->Slots + MSLC;
		unsigned int SGC = (slot->EG.state) & 3;
		unsigned int CA = (slot->cur_addr >> (SHIFT + 12)) & 0xf;
		unsigned int EG = (0x1f - (slot->EG.volume >> (EG_SHIFT + 5))) & 0x1f;
		SCSP->data[0x8 / 2] = (CA << 7) | (SGC << 5) | EG;
	}
	break;
	case 0x2a:
	case 0x2b:
		SCSP->data[0x2a / 2] = MCIEB;
		break;
	case 0x2c:
	case 0x2d:
		SCSP->data[0x2c / 2] = MCIPD;
		break;
	}
}

void SCSP_w8(int chip, UINT32 addr, UINT8 val)
{
	SCSP=SCSPs+chip;
	addr&=0xffff;
	if(addr<0x400)
	{
		int slot=addr/0x20;
		addr&=0x1f;
		SCSP->Slots[slot].datab[addr^1] = val;
		SCSP->Changed |= (UINT32)1 << slot;
		SCSP_UpdateSlotReg(slot,(addr^1)&0x1f);
	}
	else if(addr<0x430)
	{
		SCSP->datab[(addr&0x3f)^1] = val;
		SCSP_UpdateReg((addr^1)&0x3f);
	}
	else if(addr<0x600)
		;	/* nothing there */
	else if(addr<0x680)
		SCSP->RINGBUF[(addr-0x600)/2]=val;
	else if(addr>=0x700)
	{
		SCSP->DSP.StepsValid = false;	/* the program may be written */
		if (addr < 0x780)
			((unsigned char *)SCSP->DSP.COEF)[(addr - 0x700) ^ 1] = val;
		else if (addr < 0x7C0)
			((unsigned char *)SCSP->DSP.MADRS)[(addr - 0x780) ^ 1] = val;
		else if (addr < 0x800)
			;	/* nothing there: MADRS has 32 words */
		else if (addr < 0xC00)
			((unsigned char *)SCSP->DSP.MPRO)[(addr - 0x800) ^ 1] = val;
		if (addr == 0xBF0)
			SCSPDSP_Start(&SCSP->DSP);
	}
}

/* Puts a word into the registers, which do not know of it yet */
static void SCSP_StoreWord(UINT32 addr, UINT16 val)
{
	if(addr<0x400)
	{
		SCSP->Slots[addr/0x20].data[(addr&0x1f)/2] = val;
		SCSP->Changed |= (UINT32)1 << (addr/0x20);
	}
	else if(addr<0x430)
		SCSP->data[(addr&0x3f)/2] = val;
	else if(addr<0x600)
		;	/* nothing there */
	else if(addr<0x680)
		SCSP->RINGBUF[(addr - 0x600) / 2] = val;
	else if(addr<0x700)
		;
	else if (addr < 0x780)
		SCSP->DSP.COEF[(addr - 0x700) / 2] = val;
	else if (addr < 0x7c0)
		SCSP->DSP.MADRS[(addr - 0x780) / 2] = val;
	else if (addr < 0x800)
		;	/* nothing there: MADRS has 32 words */
	else if (addr < 0xC00)
		SCSP->DSP.MPRO[(addr - 0x800) / 2] = val;
}

/* Makes the chip follow a word that has been stored */
static void SCSP_WordWritten(UINT32 addr)
{
	if(addr<0x400)
		SCSP_UpdateSlotReg(addr/0x20,addr&0x1f);
	else if(addr<0x430)
		SCSP_UpdateReg(addr&0x3f);
	else if(addr>=0x700)
		SCSP->DSP.StepsValid = false;	/* the program may be written */
}

void SCSP_w16(int chip, UINT32 addr, UINT16 val)
{
	SCSP=SCSPs+chip;
	addr&=0xfffe;
	SCSP_StoreWord(addr, val);
	SCSP_WordWritten(addr);
	if (addr == 0xBF0)
		SCSPDSP_Start(&SCSP->DSP);
}

void SCSP_w32(int chip, UINT32 addr, UINT32 val)
{
	SCSP=SCSPs+chip;
	addr&=0xfffe;
	/* Both words are in before the chip acts on either */
	SCSP_StoreWord(addr, (UINT16)(val>>16));
	SCSP_StoreWord(addr+2, (UINT16)val);
	SCSP_WordWritten(addr);
	SCSP_WordWritten(addr+2);
	if (addr == 0xBF0)
		SCSPDSP_Start(&SCSP->DSP);
}

UINT8 SCSP_r8(int chip, UINT32 addr)
{
	unsigned char v=0;
	SCSP=SCSPs+chip;
	addr&=0xffff;
	if(addr<0x400)
	{
		int slot=addr/0x20;
		addr&=0x1f;
		v=SCSP->Slots[slot].datab[addr^1];
	}
	else if(addr<0x430)
	{
		SCSP_UpdateRegR(addr&0x3f);
		v=SCSP->datab[(addr&0x3f)^1];
	}
	return v;
}

UINT16 SCSP_r16(int chip, UINT32 addr)
{
	unsigned short v=0;
	SCSP=SCSPs+chip;
	addr&=0xfffe;
	if(addr<0x400)
		v=SCSP->Slots[addr/0x20].data[(addr&0x1f)/2];
	else if(addr<0x430)
	{
		SCSP_UpdateRegR(addr & 0x3f);
		v=SCSP->data[(addr&0x3f)/2];
	}
	else if(addr<0x600)
		;	/* nothing there */
	else if (addr < 0x680)
		v = SCSP->RINGBUF[(addr - 0x600) / 2];
	else if (addr >= 0x700)
	{
		if (addr < 0x780)
			v = SCSP->DSP.COEF[(addr - 0x700) / 2];
		else if (addr < 0x7c0)
			v = SCSP->DSP.MADRS[(addr - 0x780) / 2];
		else if (addr < 0x800)
			;
		else if (addr < 0xC00)
			v = SCSP->DSP.MPRO[(addr - 0x800) / 2];
		else if (addr < 0xE00)
		{
			if (addr & 2)
				v = SCSP->DSP.TEMP[(addr >> 2) & 0x7f] & 0xffff;
			else
				v = SCSP->DSP.TEMP[(addr >> 2) & 0x7f] >> 16;
		}
		else if (addr < 0xE80)
		{
			if (addr & 2)
				v = SCSP->DSP.MEMS[(addr >> 2) & 0x1f] & 0xffff;
			else
				v = SCSP->DSP.MEMS[(addr >> 2) & 0x1f] >> 16;
		}
		else if (addr < 0xEC0)
		{
			if (addr & 2)
				v = SCSP->DSP.MIXS[(addr >> 2) & 0xf] & 0xffff;
			else
				v = SCSP->DSP.MIXS[(addr >> 2) & 0xf] >> 16;
		}
		else if (addr < 0xEE0)
			v = SCSP->DSP.EFREG[(addr - 0xec0) / 2];
		else if (addr < 0xEE4)
			v = SCSP->DSP.EXTS[(addr - 0xee0) / 2];
	}
	return v;
}

void SCSP_MidiIn(UINT8 val)
{
	const int idxW = retro_atomic_load_relaxed_int(&MidiW);

	retro_atomic_store_relaxed_int(&MidiStack[idxW], val);
	retro_atomic_store_release_int(&MidiW, (idxW + 1) & MIDI_STACK_SIZE_MASK);
}


/******************************************************************************
 Output
******************************************************************************/

/* A sample of a chip: its slots, then its DSP with what they sent it. Adds to @left and @right. */
static INLINE void SCSP_UpdateChip(struct _SCSP *chip, signed int *left, signed int *right)
{
	signed int smpl = 0, smpr = 0;
	UINT32 playing = chip->Playing;
	int i;

	if (chip->Changed)
		SCSP_DecodeSlots(chip);

	/* The sound stack has a place for each slot of the last two samples */
	for (i = 0; playing; ++i, playing >>= 1)
	{
		struct _SLOT *slot;
		signed int sample;

		if (!(playing & 0xff))
		{
			i += 7;
			playing >>= 7;
			continue;
		}
		if (!(playing & 1))
			continue;
		slot   = chip->Slots + i;
		sample = SCSP_UpdateSlot(chip, slot, (chip->BUFPTR + i) & 63);
		chip->DSP.MIXS[slot->Input] += (sample * slot->Send) >> (SHIFT - 2);
		smpl += (sample * slot->Left) >> SHIFT;
		smpr += (sample * slot->Right) >> SHIFT;
		if (!slot->active)
			chip->Playing &= ~((UINT32)1 << i);
	}
	chip->BUFPTR = (chip->BUFPTR + 32) & 63;

	SCSPDSP_Step(&chip->DSP);

	for (i = 0; i < chip->NumReturns; ++i)
	{
		const struct _RETURN *ret = &chip->Returns[i];
		const signed int sample   = chip->DSP.EFREG[ret->Output];

		smpl += (sample * ret->Left) >> SHIFT;
		smpr += (sample * ret->Right) >> SHIFT;
	}

	*left  += smpl;
	*right += smpr;
}

/* A sample of the mix, rounded to the 16 bits of the output */
#define OUTPUT16(x) ((x) >= 32767.0f ? 32767 : ((x) <= -32768.0f ? -32768 : (INT16)((x) < 0.0f ? (x) - 0.5f : (x) + 0.5f)))

void SCSP_Update(INT16 *out, const float *music, int nsamples, const float *gains, bool flip_stereo)
{
	const int leftOut = flip_stereo ? 1 : 0;
	INT32 s;

	for (s = 0; s < nsamples; ++s)
	{
		signed int smpfl = 0, smpfr = 0;
		signed int smprl = 0, smprr = 0;

		SCSP_UpdateChip(&SCSPs[0], &smpfl, &smpfr);
		SCSP_UpdateChip(&SCSPs[1], &smprl, &smprr);

		if (DAC18B((&SCSPs[0])))
		{
			smpfl = ICLIP18(smpfl);
			smpfr = ICLIP18(smpfr);
		}
		else
		{
			smpfl = ICLIP16(smpfl >> 2);
			smpfr = ICLIP16(smpfr >> 2);
		}

		if (DAC18B((&SCSPs[1])))
		{
			smprl = ICLIP18(smprl);
			smprr = ICLIP18(smprr);
		}
		else
		{
			smprl = ICLIP16(smprl >> 2);
			smprr = ICLIP16(smprr >> 2);
		}

		/* The four channels and the music become the stereo output */
		{
			float left  = (float)smpfl * gains[SCSP_GAIN_FRONT]     + (float)smprl * gains[SCSP_GAIN_REAR];
			float right = (float)smpfr * gains[SCSP_GAIN_FRONT + 1] + (float)smprr * gains[SCSP_GAIN_REAR + 1];

			if (music)
			{
				left  += music[0] * gains[SCSP_GAIN_MUSIC];
				right += music[1] * gains[SCSP_GAIN_MUSIC + 1];
				music += 2;
			}
			out[leftOut]     = OUTPUT16(left);
			out[leftOut ^ 1] = OUTPUT16(right);
			out += 2;
		}

		SCSP_TimersAddTicks(1);
		CheckPendingIRQ();
		LastDiff = M68KRun(CYCLES_PER_SAMPLE - LastDiff) - (CYCLES_PER_SAMPLE - LastDiff);
	}
}


/******************************************************************************
 Initialization and Save States
******************************************************************************/

void SCSP_Init(UINT8 *ram1, UINT8 *ram2, bool legacy_dsp)
{
	int i;

	LegacySound = legacy_dsp;

	SCSP=SCSPs+1;
	memset(SCSP,0,sizeof(struct _SCSP));
	SCSP->Master=0;
	SCSPDSP_Init(&SCSP->DSP);
	SCSP=SCSPs+0;
	memset(SCSP,0,sizeof(struct _SCSP));
	SCSPDSP_Init(&SCSP->DSP);
	SCSP->Master=1;
	MidiR=0;
	retro_atomic_int_init(&MidiW, 0);
	MidiOutR=MidiOutW=0;
	MidiOutFill=0;
	MidiInUnderruns=0;

	for (i = 0; i < 0x400; ++i) {
		float envDB = ((float)(3 * (i - 0x3ff))) / 32.0f;
		float scale = (float)(1 << SHIFT);
		EG_TABLE[i] = (INT32)(pow(10.0, envDB / 20.0)*scale);
	}

	for(i=0;i<0x10000;++i)
	{
		int iTL =(i>>0x0)&0xff;
		int iPAN=(i>>0x8)&0x1f;
		int iSDL=(i>>0xd)&0x07;
		float TL=1.0;
		float SegaDB=0;
		float PAN=1.0;
		float LPAN;
		float SDL=1.0;

		if(iTL&0x01) SegaDB-=0.4f;
		if(iTL&0x02) SegaDB-=0.8f;
		if(iTL&0x04) SegaDB-=1.5f;
		if(iTL&0x08) SegaDB-=3.0f;
		if(iTL&0x10) SegaDB-=6.0f;
		if(iTL&0x20) SegaDB-=12.0f;
		if(iTL&0x40) SegaDB-=24.0f;
		if(iTL&0x80) SegaDB-=48.0f;

		TL=powf(10.0f,SegaDB/20.0f);

		SegaDB=0;
		if(iPAN&0x1) SegaDB-=3.0f;
		if(iPAN&0x2) SegaDB-=6.0f;
		if(iPAN&0x4) SegaDB-=12.0f;
		if(iPAN&0x8) SegaDB-=24.0f;

		if(iPAN==0xf) PAN=0.0;
		else if(iPAN==0x1f) PAN=0.0;
		else PAN=powf(10.0f,SegaDB/20.0f);

		LPAN=(iPAN<0x10)?PAN:1.0f;

		if(iSDL)
			SDL=powf(10.0f,(SDLT[iSDL])/20.0f);
		else
			SDL=0.0;

		LPANTABLE[i]=(UINT16)FIX((4.0*LPAN*TL*SDL));
	}

	ARTABLE[0]=DRTABLE[0]=0;	/* infinite time */
	ARTABLE[1]=DRTABLE[1]=0;
	for(i=2;i<64;++i)
	{
		double t,step,scale;
		t=ARTimes[i];	/* in ms */
		if(t!=0.0)
		{
			step=(1023*1000.0)/(44100.0*t);
			scale=(double) (1<<EG_SHIFT);
			ARTABLE[i]=(int) (step*scale);
		}
		else
			ARTABLE[i]=1024<<EG_SHIFT;

		t=DRTimes[i];	/* in ms */
		step=(1023*1000.0)/(44100.0*t);
		scale=(double) (1<<EG_SHIFT);
		DRTABLE[i]=(int) (step*scale);
	}

	for(i=0;i<32;++i)
	{
		SCSPs[0].Slots[i].slot=i;
		/* Idle slots are in their release phase, from which a key on starts them */
		SCSPs[0].Slots[i].EG.state=RELEASE;
		SCSPs[1].Slots[i].EG.state=RELEASE;
	}

	LFO_Init();
	SCSPs[0].Changed = 0xffffffff;
	SCSPs[1].Changed = 0xffffffff;

	SCSPs->data[0x20 / 2] = 0;
	TimCnt[0] = 0xffff;
	TimCnt[1] = 0xffff;
	TimCnt[2] = 0xffff;

	SCSPs[0].SCSPRAM=ram1;
	SCSPs[0].DSP.SCSPRAM=(unsigned short*) ram1;
	SCSPs[1].SCSPRAM=ram2;
	SCSPs[1].DSP.SCSPRAM=(unsigned short*) ram2;
}

void SCSP_SaveState(blockfile_t *StateFile)
{
	UINT8 midiStack[MIDI_STACK_SIZE];
	UINT8 midiW, midiInFill;
	int i, j;

	blockfile_new_block(StateFile, "SCSP x 2", "Src/Sound/SCSP.cpp");

	blockfile_write(StateFile, &IrqTimA, sizeof(IrqTimA));
	blockfile_write(StateFile, &IrqTimBC, sizeof(IrqTimBC));
	blockfile_write(StateFile, &IrqMidi, sizeof(IrqMidi));
	blockfile_write(StateFile, MidiOutStack, sizeof(MidiOutStack));
	blockfile_write(StateFile, &MidiOutW, sizeof(MidiOutW));
	blockfile_write(StateFile, &MidiOutR, sizeof(MidiOutR));
	for (i = 0; i < MIDI_STACK_SIZE; ++i)
		midiStack[i] = (UINT8)retro_atomic_load_relaxed_int(&MidiStack[i]);
	blockfile_write(StateFile, midiStack, sizeof(midiStack));
	blockfile_write(StateFile, &MidiOutFill, sizeof(MidiOutFill));
	midiW = (UINT8)retro_atomic_load_acquire_int(&MidiW);
	midiInFill = (UINT8)(midiW - MidiR - MidiInUnderruns);
	blockfile_write(StateFile, &midiInFill, sizeof(midiInFill));
	blockfile_write(StateFile, &midiW, sizeof(midiW));
	blockfile_write(StateFile, &MidiR, sizeof(MidiR));
	blockfile_write(StateFile, TimPris, sizeof(TimPris));
	blockfile_write(StateFile, TimCnt, sizeof(TimCnt));

	for (i = 0; i < 2; i++)
	{
		blockfile_write(StateFile, SCSPs[i].datab, sizeof(SCSPs[i].datab));
		blockfile_write(StateFile, &(SCSPs[i].BUFPTR), sizeof(SCSPs[i].BUFPTR));
		blockfile_write(StateFile, &(SCSPs[i].Master), sizeof(SCSPs[i].Master));

		for (j = 0; j < 32; j++)
		{
			struct _SLOT *slot = &SCSPs[i].Slots[j];
			UINT64	baseOffset;
			UINT8	egState;

			blockfile_write(StateFile, slot->datab, sizeof(slot->datab));
			blockfile_write(StateFile, &(slot->active), sizeof(slot->active));
			baseOffset = slot->start;
			blockfile_write(StateFile, &baseOffset, sizeof(baseOffset));
			blockfile_write(StateFile, &(slot->cur_addr), sizeof(slot->cur_addr));
			blockfile_write(StateFile, &(slot->nxt_addr), sizeof(slot->nxt_addr));
			blockfile_write(StateFile, &(slot->step), sizeof(slot->step));
			blockfile_write(StateFile, &(slot->Back), sizeof(slot->Back));
			blockfile_write(StateFile, &(slot->slot), sizeof(slot->slot));
			blockfile_write(StateFile, &(slot->Prev), sizeof(slot->Prev));

			blockfile_write(StateFile, &(slot->EG.volume), sizeof(slot->EG.volume));
			egState = slot->EG.state;
			blockfile_write(StateFile, &egState, sizeof(egState));
			blockfile_write(StateFile, &(slot->EG.step), sizeof(slot->EG.step));
			blockfile_write(StateFile, &(slot->EG.AR), sizeof(slot->EG.AR));
			blockfile_write(StateFile, &(slot->EG.D1R), sizeof(slot->EG.D1R));
			blockfile_write(StateFile, &(slot->EG.D2R), sizeof(slot->EG.D2R));
			blockfile_write(StateFile, &(slot->EG.RR), sizeof(slot->EG.RR));
			blockfile_write(StateFile, &(slot->EG.DL), sizeof(slot->EG.DL));
			blockfile_write(StateFile, &(slot->EG.EGHOLD), sizeof(slot->EG.EGHOLD));
			blockfile_write(StateFile, &(slot->EG.LPLINK), sizeof(slot->EG.LPLINK));

			blockfile_write(StateFile, &(slot->PLFO.phase), sizeof(slot->PLFO.phase));
			blockfile_write(StateFile, &(slot->PLFO.phase_step), sizeof(slot->PLFO.phase_step));

			blockfile_write(StateFile, &(slot->ALFO.phase), sizeof(slot->ALFO.phase));
			blockfile_write(StateFile, &(slot->ALFO.phase_step), sizeof(slot->ALFO.phase_step));
		}

		blockfile_write(StateFile, &(SCSPs[i].DSP.RBP), sizeof(SCSPs[i].DSP.RBP));
		blockfile_write(StateFile, &(SCSPs[i].DSP.RBL), sizeof(SCSPs[i].DSP.RBL));
		blockfile_write(StateFile, SCSPs[i].DSP.COEF, sizeof(SCSPs[i].DSP.COEF));
		blockfile_write(StateFile, SCSPs[i].DSP.MADRS, sizeof(SCSPs[i].DSP.MADRS));
		blockfile_write(StateFile, SCSPs[i].DSP.MPRO, sizeof(SCSPs[i].DSP.MPRO));
		blockfile_write(StateFile, SCSPs[i].DSP.TEMP, sizeof(SCSPs[i].DSP.TEMP));
		blockfile_write(StateFile, SCSPs[i].DSP.MEMS, sizeof(SCSPs[i].DSP.MEMS));
		blockfile_write(StateFile, &(SCSPs[i].DSP.DEC), sizeof(SCSPs[i].DSP.DEC));
		blockfile_write(StateFile, SCSPs[i].DSP.MIXS, sizeof(SCSPs[i].DSP.MIXS));
		blockfile_write(StateFile, SCSPs[i].DSP.EXTS, sizeof(SCSPs[i].DSP.EXTS));
		blockfile_write(StateFile, SCSPs[i].DSP.EFREG, sizeof(SCSPs[i].DSP.EFREG));
		blockfile_write(StateFile, &(SCSPs[i].DSP.Stopped), sizeof(SCSPs[i].DSP.Stopped));
		blockfile_write(StateFile, &(SCSPs[i].DSP.LastStep), sizeof(SCSPs[i].DSP.LastStep));
	}
}

void SCSP_LoadState(blockfile_t *StateFile)
{
	UINT8 midiStack[MIDI_STACK_SIZE];
	UINT8 midiW = 0, midiInFill = 0;
	int i, j;

	if (!blockfile_find_block(StateFile, "SCSP x 2"))
	{
		ErrorLog("Unable to load SCSP state. Save state file is corrupt.");
		return;
	}

	blockfile_read(StateFile, &IrqTimA, sizeof(IrqTimA));
	blockfile_read(StateFile, &IrqTimBC, sizeof(IrqTimBC));
	blockfile_read(StateFile, &IrqMidi, sizeof(IrqMidi));
	blockfile_read(StateFile, MidiOutStack, sizeof(MidiOutStack));
	blockfile_read(StateFile, &MidiOutW, sizeof(MidiOutW));
	blockfile_read(StateFile, &MidiOutR, sizeof(MidiOutR));
	memset(midiStack, 0, sizeof(midiStack));
	blockfile_read(StateFile, midiStack, sizeof(midiStack));
	for (i = 0; i < MIDI_STACK_SIZE; ++i)
		retro_atomic_store_relaxed_int(&MidiStack[i], midiStack[i]);
	blockfile_read(StateFile, &MidiOutFill, sizeof(MidiOutFill));
	blockfile_read(StateFile, &midiInFill, sizeof(midiInFill));
	blockfile_read(StateFile, &midiW, sizeof(midiW));
	blockfile_read(StateFile, &MidiR, sizeof(MidiR));
	MidiInUnderruns = (UINT8)(midiW - MidiR - midiInFill);
	retro_atomic_store_release_int(&MidiW, midiW);
	blockfile_read(StateFile, TimPris, sizeof(TimPris));
	blockfile_read(StateFile, TimCnt, sizeof(TimCnt));

	for (i = 0; i < 2; i++)
	{
		blockfile_read(StateFile, SCSPs[i].datab, sizeof(SCSPs[i].datab));
		blockfile_read(StateFile, &(SCSPs[i].BUFPTR), sizeof(SCSPs[i].BUFPTR));
		blockfile_read(StateFile, &(SCSPs[i].Master), sizeof(SCSPs[i].Master));

		for (j = 0; j < 32; j++)
		{
			struct _SLOT *slot = &SCSPs[i].Slots[j];
			UINT64	baseOffset;
			UINT8	egState;

			blockfile_read(StateFile, slot->datab, sizeof(slot->datab));
			blockfile_read(StateFile, &(slot->active), sizeof(slot->active));
			blockfile_read(StateFile, &baseOffset, sizeof(baseOffset));
			slot->start = (UINT32)(baseOffset&0xFFFFF);
			blockfile_read(StateFile, &(slot->cur_addr), sizeof(slot->cur_addr));
			blockfile_read(StateFile, &(slot->nxt_addr), sizeof(slot->nxt_addr));
			blockfile_read(StateFile, &(slot->step), sizeof(slot->step));
			blockfile_read(StateFile, &(slot->Back), sizeof(slot->Back));
			blockfile_read(StateFile, &(slot->slot), sizeof(slot->slot));
			blockfile_read(StateFile, &(slot->Prev), sizeof(slot->Prev));

			blockfile_read(StateFile, &(slot->EG.volume), sizeof(slot->EG.volume));
			blockfile_read(StateFile, &egState, sizeof(egState));
			slot->EG.state = (_STATE) egState;
			blockfile_read(StateFile, &(slot->EG.step), sizeof(slot->EG.step));
			blockfile_read(StateFile, &(slot->EG.AR), sizeof(slot->EG.AR));
			blockfile_read(StateFile, &(slot->EG.D1R), sizeof(slot->EG.D1R));
			blockfile_read(StateFile, &(slot->EG.D2R), sizeof(slot->EG.D2R));
			blockfile_read(StateFile, &(slot->EG.RR), sizeof(slot->EG.RR));
			blockfile_read(StateFile, &(slot->EG.DL), sizeof(slot->EG.DL));
			blockfile_read(StateFile, &(slot->EG.EGHOLD), sizeof(slot->EG.EGHOLD));
			blockfile_read(StateFile, &(slot->EG.LPLINK), sizeof(slot->EG.LPLINK));

			blockfile_read(StateFile, &(slot->PLFO.phase), sizeof(slot->PLFO.phase));
			blockfile_read(StateFile, &(slot->PLFO.phase_step), sizeof(slot->PLFO.phase_step));

			blockfile_read(StateFile, &(slot->ALFO.phase), sizeof(slot->ALFO.phase));
			blockfile_read(StateFile, &(slot->ALFO.phase_step), sizeof(slot->ALFO.phase_step));

			/* The tables of the LFOs follow from the registers */
			Compute_LFO(slot);
		}

		blockfile_read(StateFile, &(SCSPs[i].DSP.RBP), sizeof(SCSPs[i].DSP.RBP));
		blockfile_read(StateFile, &(SCSPs[i].DSP.RBL), sizeof(SCSPs[i].DSP.RBL));
		blockfile_read(StateFile, SCSPs[i].DSP.COEF, sizeof(SCSPs[i].DSP.COEF));
		blockfile_read(StateFile, SCSPs[i].DSP.MADRS, sizeof(SCSPs[i].DSP.MADRS));
		blockfile_read(StateFile, SCSPs[i].DSP.MPRO, sizeof(SCSPs[i].DSP.MPRO));
		blockfile_read(StateFile, SCSPs[i].DSP.TEMP, sizeof(SCSPs[i].DSP.TEMP));
		blockfile_read(StateFile, SCSPs[i].DSP.MEMS, sizeof(SCSPs[i].DSP.MEMS));
		blockfile_read(StateFile, &(SCSPs[i].DSP.DEC), sizeof(SCSPs[i].DSP.DEC));
		blockfile_read(StateFile, SCSPs[i].DSP.MIXS, sizeof(SCSPs[i].DSP.MIXS));
		blockfile_read(StateFile, SCSPs[i].DSP.EXTS, sizeof(SCSPs[i].DSP.EXTS));
		blockfile_read(StateFile, SCSPs[i].DSP.EFREG, sizeof(SCSPs[i].DSP.EFREG));
		blockfile_read(StateFile, &(SCSPs[i].DSP.Stopped), sizeof(SCSPs[i].DSP.Stopped));
		blockfile_read(StateFile, &(SCSPs[i].DSP.LastStep), sizeof(SCSPs[i].DSP.LastStep));
		SCSPs[i].DSP.StepsValid = false;

		SCSPs[i].Changed = 0xffffffff;
		SCSPs[i].Playing = 0;
		for (j = 0; j < 32; j++)
			if (SCSPs[i].Slots[j].active)
				SCSPs[i].Playing |= (UINT32)1 << j;
	}
}
