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
 * SCSPDSP.cpp
 * 
 * SCSP DSP emulation.
 */
 
#include "Supermodel.h"
#include "SCSPDSP.h"
//#include <assert.h>
#define assert(x)	;	// disable assert() for releases
//#include <memory.h>
//#include <stdio.h>
//#include <malloc.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#pragma warning(disable:4311)

#define DYNBUF	0x10000

//this doesn't work at all
//#define USEFLOATPACK

//the PACK func in asm plus mov [esi],ax
/*unsigned char PackFunc[]={0x8B,0xD8,0xA9,0x00,0x00,0x80,0x00,0x75,0x02,0xF7,0xD3,0xF7,0xD3,0x0F,0xBD,0xCB,
						  0xF7,0xD9,0xC1,0xE0,0x08,0x83,0xC1,0x16,0xD3,0xE0,0xC1,0xF8,0x13,0xC1,0xE1,0x0B,
						  0x25,0xFF,0x87,0x00,0x00,0x0B,0xC1,0x66,0x89,0x06};
unsigned char UnpackFunc[]={0x8B,0xD8,0x8B,0xC8,0x81,0xE3,0x00,0x80,0x00,0x00,0x25,0xFF,0x07,
							0x00,0x00,0xC1,0xE9,0x0B,0xC1,0xE0,0x0B,0xC1,0xE3,0x08,0x83,0xE1,0x0F,0x0B,0xC3,
							0xD1,0xEB,0x81,0xF3,0x00,0x00,0x40,0x00,0x0B,0xC3,0x83,0xC1,0x08,0xC1,0xE0,0x08,
							0xD3,0xF8};
*/

//#if 0
//unsigned short inline PACK(signed int val)
//{
///*	signed int v1=val;
//	int n=0;
//	while(((v1>>22)&1) == ((v1>>23)&1))
//	{
//		v1<<=1;
//		++n;
//	}
//	v1<<=8;
//	v1>>=11+8;
//	v1=(v1&(~0x7800))|(n<<11);
//	return v1;
//*/
//#ifdef USEFLOATPACK
//	unsigned short f;
//	__asm
//	{
//		mov eax,val
//		mov ebx,eax
//		test eax,0x00800000
//		jne negval
//		not ebx
//negval:	not ebx
//		bsr ecx,ebx
//		neg ecx
//		shl eax,8
//		add ecx,22
//		shl eax,cl
//		sar eax,8+11
//		shl ecx,11
//		and eax,~0x7800
//		or eax,ecx
//		mov f,ax
//	}
//	return f;
//#else
//
//	//cut to 16 bits
//	unsigned int f=((unsigned int ) val)>>8;
//	return f;
//#endif
//}
//
//signed int inline UNPACK(unsigned short val)
//{
///*	if(val)
//		int a=1;
//	unsigned int mant=val&0x7ff;
//	unsigned int exp=(val>>11)&0xf;
//	unsigned int sign=(val>>15)&1;
//	signed int r=0;
//	r|=mant<<11;
//	r|=sign<<23;
//	r|=(sign^1)<<22;
//
//	//signed int r=val<<8;
//	//if(r&0x00800000)
//	//	r|=0xFF000000;
//	r<<=8;
//	r>>=8+exp;
//	return r;
//*/
//#ifdef USEFLOATPACK
//	signed int r;
//	__asm
//	{
//		xor eax,eax
//		mov ax,val
//		mov ebx,eax
//		mov ecx,eax
//		and ebx,0x8000
//		and eax,0x07ff
//		shr ecx,11
//		shl eax,11
//		shl ebx,8
//		and ecx,0xF
//		or eax,ebx
//		shr ebx,1
//		xor ebx,0x00400000
//		or eax,ebx
//		add ecx,8
//		shl eax,8
//		sar eax,cl
//		mov r,eax
//	}
//#else
//	//unpack 16->24
//	signed int r=val<<8;
//	r<<=8;
//	r>>=8;
//#endif
//	return r;
//}
//#else

static UINT16 PACK(INT32 val)
{
	int sign = (val >> 23) & 0x1;
	UINT32 temp = ((UINT32)val ^ ((UINT32)val << 1)) & 0xFFFFFF;
	int exponent = 12;

	// leading zeros of the 24-bit value, up to 12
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
//#endif

void SCSPDSP_Init(_SCSPDSP *DSP)
{
	memset(DSP, 0, sizeof(_SCSPDSP));
	DSP->RBL = (8 * 1024); // Initial RBL is 0
	DSP->Stopped = true;
}
//#ifndef DYNDSP
enum
{
	DSP_IN_MEMS		= 1 << 0,	// input is read and comes from MEMS, MIXS or EXTS
	DSP_IN_MIXS		= 1 << 1,
	DSP_IN_EXTS		= 1 << 2,
	DSP_IN_MEMVAL	= 1 << 3,	// input is the value written by IWT in this step
	DSP_IWT			= 1 << 4,
	DSP_B_ACC		= 1 << 5,
	DSP_B_TEMP		= 1 << 6,
	DSP_B_NEG		= 1 << 7,
	DSP_X_INPUTS	= 1 << 8,
	DSP_Y_COEF		= 1 << 9,
	DSP_Y_HI		= 1 << 10,
	DSP_Y_LO		= 1 << 11,
	DSP_YRL			= 1 << 12,
	DSP_SHIFTED		= 1 << 13,	// shifter output is used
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

static void SCSPDSP_Decode(_SCSPDSP *DSP)
{
	int step;

	DSP->StepsAbort = false;
	DSP->StepsValid = true;

	for (step = 0; step < DSP->LastStep; ++step)
	{
		const UINT16 *IPtr = DSP->MPRO + step * 4;
		_SCSPDSP_STEP *s = &DSP->Steps[step];
		UINT32 flags = 0;
		UINT32 IRA = (IPtr[1] >> 6) & 0x3F;

		if (IRA > 0x31)		// colmns97 hits this
		{
			DSP->StepsAbort = true;
			break;
		}

		s->TRA = (IPtr[0] >> 8) & 0x7F;
		s->TWA = (IPtr[0] >> 0) & 0x7F;
		s->IWA = (IPtr[1] >> 0) & 0x1F;
		s->EWA = (IPtr[2] >> 8) & 0x0F;
		s->SHIFT = (IPtr[2] >> 4) & 0x03;
		s->COEF = (IPtr[3] >> 9) & 0x3f;
		s->MASA = (IPtr[3] >> 2) & 0x1f;	//???

		if (IPtr[0] & 0x0080) flags |= DSP_TWT;
		if (IPtr[1] & 0x8000) flags |= DSP_X_INPUTS;
		if (IPtr[1] & 0x0020) flags |= DSP_IWT;
		if (IPtr[2] & 0x8000) flags |= DSP_TABLE;
		if (IPtr[2] & 0x1000) flags |= DSP_EWT;
		if (IPtr[2] & 0x0080) flags |= DSP_ADRL;
		if (IPtr[2] & 0x0040) flags |= DSP_FRCL;
		if (IPtr[2] & 0x0008) flags |= DSP_YRL;
		if (IPtr[3] & 0x8000) flags |= DSP_NOFL;	//????
		if (IPtr[3] & 0x0002) flags |= DSP_ADREB;
		if (IPtr[3] & 0x0001) flags |= DSP_NXADR;

		if (step & 1)	//memory only allowed on odd? DoA inserts NOPs on even
		{
			if (IPtr[2] & 0x4000) flags |= DSP_MWT;
			if (IPtr[2] & 0x2000) flags |= DSP_MRD;
		}

		if (!(IPtr[2] & 0x0002))	//ZERO
		{
			flags |= (IPtr[2] & 0x0001) ? DSP_B_ACC : DSP_B_TEMP;
			if (IPtr[2] & 0x0004) flags |= DSP_B_NEG;
		}

		switch ((IPtr[1] >> 13) & 0x03)		//YSEL
		{
		case 1: flags |= DSP_Y_COEF; break;
		case 2: flags |= DSP_Y_HI; break;
		case 3: flags |= DSP_Y_LO; break;
		}

		if ((flags & (DSP_X_INPUTS | DSP_YRL)) || ((flags & DSP_ADRL) && s->SHIFT != 3))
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

		if ((flags & (DSP_TWT | DSP_FRCL | DSP_MWT | DSP_EWT)) || ((flags & DSP_ADRL) && s->SHIFT == 3))
			flags |= DSP_SHIFTED;

		s->Flags = flags;
	}

	DSP->NumSteps = step;
}

void SCSPDSP_Step(_SCSPDSP *DSP)
{
	INT32 ACC = 0;    //26 bit
	INT32 SHIFTED = 0;    //24 bit
	INT32 INPUTS = 0; //24 bit
	INT32 MEMVAL = 0;
	INT32 FRC_REG = 0;    //13 bit
	INT32 Y_REG = 0;      //24 bit
	UINT32 ADRS_REG = 0;  //13 bit
	const _SCSPDSP_STEP *s, *end;
	UINT16 *RAM;
	UINT32 DEC, ringMask, ringBase;

	if (DSP->Stopped)
		return;

	if (!DSP->StepsValid)
		SCSPDSP_Decode(DSP);

	// None of these change while the program runs
	RAM = DSP->SCSPRAM;
	DEC = DSP->DEC;
	ringMask = DSP->RBL - 1;
	ringBase = DSP->RBP << 12;

	memset(DSP->EFREG, 0, 2 * 16);

	//operations are done at 24 bit precision
	for (s = DSP->Steps, end = s + DSP->NumSteps; s != end; ++s)
	{
		const UINT32 flags = s->Flags;
		INT32 B, X, Y;

		//INPUTS RW
		if (flags & DSP_IN_MEMS)
			INPUTS = (INT32)((UINT32)DSP->MEMS[s->IRA] << 8) >> 8;
		else if (flags & DSP_IN_MIXS)
			INPUTS = (INT32)((UINT32)DSP->MIXS[s->IRA] << 12) >> 8;  //MIXS is 20 bit
		else if (flags & DSP_IN_EXTS)
			INPUTS = DSP->EXTS[s->IRA] * 256;  //EXTS is 16 bit
		else if (flags & DSP_IN_MEMVAL)
			INPUTS = MEMVAL;

		if (flags & DSP_IWT)
			DSP->MEMS[s->IWA] = MEMVAL;  //MEMVAL was selected in previous MRD

		//Operand sel
		X = (INT32)((UINT32)DSP->TEMP[(s->TRA + DEC) & 0x7F] << 8) >> 8;

		B = (flags & DSP_B_ACC) ? ACC : (flags & DSP_B_TEMP) ? X : 0;
		if (flags & DSP_B_NEG)
			B = 0 - B;

		if (flags & DSP_X_INPUTS)
			X = INPUTS;

		if (flags & DSP_Y_COEF)
			Y = DSP->COEF[s->COEF] >> 3;   //COEF is 16 bits
		else if (flags & DSP_Y_HI)
			Y = (Y_REG >> 11) & 0x1FFF;
		else if (flags & DSP_Y_LO)
			Y = (Y_REG >> 4) & 0x0FFF;
		else
			Y = FRC_REG;
		Y = (INT32)((UINT32)Y << 19) >> 19;

		if (flags & DSP_YRL)
			Y_REG = INPUTS;

		//Shifter
		if (flags & DSP_SHIFTED)
		{
			SHIFTED = (s->SHIFT == 1 || s->SHIFT == 2) ? (INT32)((UINT32)ACC << 1) : ACC;
			if (s->SHIFT & 2)
				SHIFTED = (INT32)((UINT32)SHIFTED << 8) >> 8;
			else if (SHIFTED > 0x007FFFFF)
				SHIFTED = 0x007FFFFF;
			else if (SHIFTED < -0x00800000)
				SHIFTED = -0x00800000;
		}

		//ACCUM
		ACC = (INT32)(((INT64)X * (INT64)Y) >> 12) + B;

		if (flags & DSP_TWT)
			DSP->TEMP[(s->TWA + DEC) & 0x7F] = SHIFTED;

		if (flags & DSP_FRCL)
			FRC_REG = (s->SHIFT == 3) ? SHIFTED & 0x0FFF : (SHIFTED >> 11) & 0x1FFF;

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
			if (ADDR > 0x7ffff) ADDR = 0; //!! MAME has ADDR <<= 1 in here, but this seems to be wrong?

			if (flags & DSP_MRD)
				MEMVAL = (flags & DSP_NOFL) ? RAM[ADDR] << 8 : UNPACK(RAM[ADDR]);
			if (flags & DSP_MWT)
				RAM[ADDR] = (flags & DSP_NOFL) ? SHIFTED >> 8 : PACK(SHIFTED);
		}

		if (flags & DSP_ADRL)
			ADRS_REG = (s->SHIFT == 3) ? (SHIFTED >> 12) & 0xFFF : (INPUTS >> 16);

		if (flags & DSP_EWT)
			DSP->EFREG[s->EWA] += SHIFTED >> 8;
	}

	if (DSP->StepsAbort)
		return;

	--DSP->DEC;
	memset(DSP->MIXS, 0, 4 * 16);
}

void SCSPDSP_SetSample(_SCSPDSP *DSP, INT32 sample, int SEL, int MXL)
{
	//DSP->MIXS[SEL]+=sample<<(MXL+1)/*7*/;
	DSP->MIXS[SEL] += sample;
	//	if(MXL)
	//		int a=1;
}

void SCSPDSP_Start(_SCSPDSP *DSP)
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

/*
	int test=0;
	if(test)
	{
		//test
		FILE *f1;
		f1=fopen("MPRO","wb");
		fwrite(DSP->MPRO,128*4*2,1,f1);
		fwrite(DSP->COEF,64*2,1,f1);
		fwrite(DSP->MADRS,32*2,1,f1);
		fclose(f1);
	}
*/

/*	for(int t=0;t<0x10000;++t)
	{
		signed int unp=UNPACK(t);
		unsigned short t2=PACK(unp);
		if(t2!=t)
			int a=1;
	}
*/

#ifdef DYNDSP
	SCSPDSP_Recompile(DSP);
#endif
}