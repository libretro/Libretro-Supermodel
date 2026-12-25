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
 * ppc.c
 *
 * PowerPC emulator main module. Written by Ville Linde for the original
 * Supermodel project.
 */

/* IBM/Motorola PowerPC 4xx/6xx Emulator */

#include <math.h>
#include <stddef.h>
#include <string.h>

#include <retro_inline.h>

#include "ppc.h"
#include "ppc_regs.h"
#include "Jit/Jit.h"
#include "OSD/Logger.h"

/* Visual Studio has these since 2013 */
#if defined(_MSC_VER) && _MSC_VER < 1800
#include <float.h>
#define FE_TONEAREST      _RC_NEAR
#define FE_TOWARDZERO     _RC_CHOP
#define FE_UPWARD         _RC_UP
#define FE_DOWNWARD       _RC_DOWN
#define fesetround(mode)  _controlfp((mode), _MCW_RC)

static double trunc(double x)
{
	return x < 0.0 ? ceil(x) : floor(x);
}

/* To the even one of two that are as near */
static double nearbyint(double x)
{
	const double below = floor(x);
	const double part  = x - below;

	return part > 0.5 || (part == 0.5 && fmod(below, 2.0) != 0.0) ? below + 1.0 : below;
}
#else
#include <fenv.h>
#endif

/* because of fesetround */
#ifdef _MSC_VER
#pragma float_control(precise,on)
#pragma fenv_access(on)
#else
#pragma STDC FENV_ACCESS ON
#endif

/* Model 3 context provides read/write handlers */
static const bus_t *ppc_bus = NULL;

void ppc603_exception(int exception);
static void ppc603_check_interrupts(void);

#define RD				((op >> 21) & 0x1F)
#define RT				((op >> 21) & 0x1f)
#define RS				((op >> 21) & 0x1f)
#define RA				((op >> 16) & 0x1f)
#define RB				((op >> 11) & 0x1f)
#define RC				((op >> 6) & 0x1f)

#define MB				((op >> 6) & 0x1f)
#define ME				((op >> 1) & 0x1f)
#define SH				((op >> 11) & 0x1f)
#define BO				((op >> 21) & 0x1f)
#define BI				((op >> 16) & 0x1f)
#define CRFD			((op >> 23) & 0x7)
#define CRFA			((op >> 18) & 0x7)
#define FXM				((op >> 12) & 0xff)
#define SPR				(((op >> 16) & 0x1f) | ((op >> 6) & 0x3e0))

#define SIMM16			(INT32)(INT16)(op & 0xffff)
#define UIMM16			(UINT32)(op & 0xffff)

#define RCBIT			(op & 0x1)
#define OEBIT			(op & 0x400)
#define AABIT			(op & 0x2)
#define LKBIT			(op & 0x1)

#define REG(x)			(ppc.r[x])
#define LR				(ppc.lr)
#define CTR				(ppc.ctr)
#define XER				(ppc.xer)
#define CR(x)			(ppc.cr[x])
#define MSR				(ppc.msr)
#define SRR0			(ppc.srr0)
#define SRR1			(ppc.srr1)
#define SRR2			(ppc.srr2)
#define SRR3			(ppc.srr3)
#define EVPR			(ppc.evpr)
#define EXIER			(ppc.exier)
#define EXISR			(ppc.exisr)
#define DEC				(ppc.dec)

/* Stuff added for the 6xx */
#define FPR(x)			(ppc.fpr[x])
#define FM				((op >> 17) & 0xFF)
#define SPRF			(((op >> 6) & 0x3E0) | ((op >> 16) & 0x1F))

#define CHECK_SUPERVISOR()			\
	if((ppc.msr & 0x4000) != 0){	\
	}

#define CHECK_FPU_AVAILABLE()		\
	if((ppc.msr & 0x2000) == 0){	\
	}

static UINT32		ppc_field_xlat[256];

#define FPSCR_FX		0x80000000
#define FPSCR_FEX		0x40000000
#define FPSCR_VX		0x20000000
#define FPSCR_OX		0x10000000
#define FPSCR_UX		0x08000000
#define FPSCR_ZX		0x04000000
#define FPSCR_XX		0x02000000

#define BITMASK_0(n)	(UINT32)(((UINT64)1 << (n)) - 1)
#define CRBIT(x)		((UINT32)(ppc.cr[(x) >> 2] >> (3 - ((x) & 3))) & 1)
#define CR_COMPARE(a,b)	(((a) < (b)) << 3 | ((a) > (b)) << 2 | ((a) == (b)) << 1 | (XER >> 31))	/* LT, GT, EQ and XER[SO] */
#define _BIT(n)			(1 << (n))
#define GET_ROTATE_MASK(mb,me)		(ppc_rotate_mask[mb][me])
#define ADD_CA(r,a,b)		((UINT32)(r) < (UINT32)(a))
#define SUB_CA(r,a,b)		(!((UINT32)(a) < (UINT32)(b)))
#define ADD_OV(r,a,b)		((~((a) ^ (b)) & ((a) ^ (r))) & 0x80000000)
#define SUB_OV(r,a,b)		(( ((a) ^ (b)) & ((a) ^ (r))) & 0x80000000)

#define XER_SO			0x80000000
#define XER_OV			0x40000000
#define XER_CA			0x20000000
/* Sync macros: update both the full XER word and the fast xer_ca byte */
#define SET_XER_CA_SET() do { XER |= XER_CA; ppc.xer_ca = 1; } while(0)
#define SET_XER_CA_CLR() do { XER &= ~XER_CA; ppc.xer_ca = 0; } while(0)

#define MSR_POW			0x00040000	/* Power Management Enable */
#define MSR_WE			0x00040000
#define MSR_CE			0x00020000
#define MSR_ILE			0x00010000	/* Interrupt Little Endian Mode */
#define MSR_EE			0x00008000	/* External Interrupt Enable */
#define MSR_PR			0x00004000	/* Problem State */
#define MSR_FP			0x00002000	/* Floating Point Available */
#define MSR_ME			0x00001000	/* Machine Check Enable */
#define MSR_FE0			0x00000800
#define MSR_SE			0x00000400	/* Single Step Trace Enable */
#define MSR_BE			0x00000200	/* Branch Trace Enable */
#define MSR_DE			0x00000200
#define MSR_FE1			0x00000100
#define MSR_IP			0x00000040	/* Interrupt Prefix */
#define MSR_IR			0x00000020	/* Instruction Relocate */
#define MSR_DR			0x00000010	/* Data Relocate */
#define MSR_PE			0x00000008
#define MSR_PX			0x00000004
#define MSR_RI			0x00000002	/* Recoverable Interrupt Enable */
#define MSR_LE			0x00000001

#define TSR_ENW			0x80000000
#define TSR_WIS			0x40000000

#define BYTE_REVERSE16(x)	((((x) >> 8) | ((x) << 8)) & 0xFFFF)
#define BYTE_REVERSE32(x)	(((x) >> 24) | (((x) << 8) & 0x00FF0000) | (((x) >> 8) & 0x0000FF00) | ((x) << 24))

/* PPC_REGS, FPR, FPR32, BATENT, PPC_FETCH_REGION are now in ppc_regs.h */

typedef struct {
	int code;
	int subcode;
	void (* handler)(UINT32);
} PPC_OPCODE;

static PPC_REGS ppc;
static UINT32 ppc_rotate_mask[32][32];

static void ppc_change_fetch_region(UINT32 newpc)
{
	UINT32 offset;		/* unsigned wrap around can happen, that's defined behavour */
	UINT32 range;
	UINT32 i;

	for(i = 0; ppc.fetch[i].ptr != NULL; i++)
	{
		offset	= newpc - ppc.fetch[i].start;
		range	= ppc.fetch[i].end - ppc.fetch[i].start;

		if (offset <= range)
		{
			ppc.cur_fetch = ppc.fetch[i];

			ppc.op = &ppc.cur_fetch.ptr[offset / 4];
			return;
		}
	}

	DebugLog("Invalid PC %08X, previous PC %08X\n", newpc, ppc.pc);
	ErrorLog("PowerPC is out of bounds. Halting emulation until reset.");
	ppc.fatalError = true;
	ppc.interrupt_pending |= 0x8;   /* mirror for JIT chained-epilogue fast check */
}

static INLINE void ppc_change_pc(UINT32 newpc)
{
	UINT32 offset	= newpc - ppc.cur_fetch.start;

	if (offset <= ppc.cur_fetch.end - ppc.cur_fetch.start)
		ppc.op = &ppc.cur_fetch.ptr[offset / 4];
	else
		ppc_change_fetch_region(newpc);
}

/*
 * Aligned accesses to the 8 MB of RAM at address 0 are made directly. RAM holds
 * 32-bit words in host order, as set up by CModel3. The debugger watches the
 * bus, so it has to see them all there.
 */
#define IS_RAM(address, align)	(((address) & (0xff800000 | (align))) == 0)

static INLINE UINT8 READ8(UINT32 address)
{
	if (IS_RAM(address, 0))
		return ppc.ram_ptr[address ^ 3];
	return bus_read8(ppc_bus, address);
}

static INLINE UINT16 READ16(UINT32 address)
{
	if (IS_RAM(address, 1))
		return *(UINT16 *)&ppc.ram_ptr[address ^ 2];
	return bus_read16(ppc_bus, address);
}

static INLINE UINT32 READ32(UINT32 address)
{
	if (IS_RAM(address, 3))
		return *(UINT32 *)&ppc.ram_ptr[address];
	return bus_read32(ppc_bus, address);
}

static INLINE UINT64 READ64(UINT32 address)
{
	if (IS_RAM(address, 7))
		return ((UINT64)*(UINT32 *)&ppc.ram_ptr[address] << 32) | *(UINT32 *)&ppc.ram_ptr[address + 4];
	return bus_read64(ppc_bus, address);
}

static INLINE void WRITE8(UINT32 address, UINT8 data)
{
#ifdef PPC_JIT
	jit_smc_write(address);
#endif
	if (IS_RAM(address, 0))
	{
		ppc.ram_ptr[address ^ 3] = data;
		return;
	}
	bus_write8(ppc_bus, address,data);
}

static INLINE void WRITE16(UINT32 address, UINT16 data)
{
#ifdef PPC_JIT
	jit_smc_write(address);
#endif
	if (IS_RAM(address, 1))
	{
		*(UINT16 *)&ppc.ram_ptr[address ^ 2] = data;
		return;
	}
	bus_write16(ppc_bus, address,data);
}

static INLINE void WRITE32(UINT32 address, UINT32 data)
{
#ifdef PPC_JIT
	jit_smc_write(address);
#endif
	if (IS_RAM(address, 3))
	{
		*(UINT32 *)&ppc.ram_ptr[address] = data;
		return;
	}
	bus_write32(ppc_bus, address,data);
}

static INLINE void WRITE64(UINT32 address, UINT64 data)
{
#ifdef PPC_JIT
	jit_smc_write(address);
#endif
	if (IS_RAM(address, 7))
	{
		*(UINT32 *)&ppc.ram_ptr[address] = (UINT32)(data >> 32);
		*(UINT32 *)&ppc.ram_ptr[address + 4] = (UINT32)data;
		return;
	}
	bus_write64(ppc_bus, address,data);
}

/*********************************************************************/

static INLINE void SET_CR0(INT32 rd)
{
	CR(0) = CR_COMPARE(rd, 0);
}

static INLINE void SET_CR1(void)
{
	CR(1) = (ppc.fpscr >> 28) & 0xf;
}

static INLINE void SET_ADD_OV(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( ADD_OV(rd, ra, rb) )
		XER |= XER_SO | XER_OV;
	else
		XER &= ~XER_OV;
}

static INLINE void SET_SUB_OV(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( SUB_OV(rd, ra, rb) )
		XER |= XER_SO | XER_OV;
	else
		XER &= ~XER_OV;
}

static INLINE void SET_ADD_CA(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( ADD_CA(rd, ra, rb) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();
}

static INLINE void SET_SUB_CA(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( SUB_CA(rd, ra, rb) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();
}

static INLINE UINT32 check_condition_code(UINT32 bo, UINT32 bi)
{
	UINT32 bo0 = (bo & 0x10) ? 1 : 0;
	UINT32 bo1 = (bo & 0x08) ? 1 : 0;
	UINT32 bo2 = (bo & 0x04) ? 1 : 0;
	UINT32 bo3 = (bo & 0x02) ? 1 : 0;
	UINT32 ctr_ok, condition_ok;

	if (bo2 == 0)
		--CTR;

	ctr_ok = bo2 | ((CTR != 0) ^ bo3);
	condition_ok = bo0 | (CRBIT(bi) ^ (bo1 ^ 0x1));

	return ctr_ok & condition_ok;
}

static INLINE UINT64 ppc_read_timebase(void)
{
	int cycles = ppc.tb_base_icount - ppc.icount;

	/* Timebase is incremented according to timer ratio, so adjust value accordingly */
	return ppc.tb + (cycles / ppc.timer_ratio);
}

static INLINE void ppc_write_timebase_l(UINT32 tbl)
{
	UINT64 tb = ppc_read_timebase();

	ppc.tb_base_icount = ppc.icount + ((ppc.tb_base_icount - ppc.icount) % ppc.timer_ratio);

	ppc.tb = (tb&~0xffffffff)|tbl;
}

static INLINE void ppc_write_timebase_h(UINT32 tbh)
{
	UINT64 tb = ppc_read_timebase();

	ppc.tb_base_icount = ppc.icount + ((ppc.tb_base_icount - ppc.icount) % ppc.timer_ratio);

	ppc.tb = (tb&0xffffffff)|((UINT64)(tbh) << 32);
}

static INLINE UINT32 read_decrementer(void)
{
	int cycles = ppc.dec_base_icount - ppc.icount;

	/* Decrementer is decremented at same rate as timebase, so adjust value accordingly */
	return DEC - (cycles / ppc.timer_ratio);
}

static INLINE void write_decrementer(UINT32 value)
{
	if (((value&0x80000000) && !(read_decrementer()&0x80000000)))
	{
		/* trigger interrupt */
		ppc.interrupt_pending |= 0x2;
		ppc603_check_interrupts();
	}

	ppc.dec_base_icount = ppc.icount + ((ppc.dec_base_icount - ppc.icount) % ppc.timer_ratio);

	DEC = value;

	/* Check if decrementer exception occurs during execution (exception occurs after decrementer
	 * has passed through zero) */
	if ((UINT32)(ppc.dec_base_icount / ppc.timer_ratio) > DEC)
		ppc.dec_trigger_cycle = ppc.dec_base_icount - ((1 + DEC) * ppc.timer_ratio);
	else
		ppc.dec_trigger_cycle = 0x7fffffff;
}

/*********************************************************************/

static INLINE void ppc_set_spr(int spr, UINT32 value)
{
	switch (spr)
	{
		case SPR_LR:		LR = value; return;
		case SPR_CTR:		CTR = value; return;
		case SPR_XER:		XER = value; ppc.xer_ca = (value >> 29) & 1; return;
		case SPR_SRR0:		ppc.srr0 = value; return;
		case SPR_SRR1:		ppc.srr1 = value; return;
		case SPR_SPRG0:		ppc.sprg[0] = value; return;
		case SPR_SPRG1:		ppc.sprg[1] = value; return;
		case SPR_SPRG2:		ppc.sprg[2] = value; return;
		case SPR_SPRG3:		ppc.sprg[3] = value; return;
		case SPR_PVR:		return;

		case SPR603E_DEC:
			write_decrementer(value);
			return;

		case SPR603E_TBL_W:
		case SPR603E_TBL_R: /* special 603e case */
			ppc_write_timebase_l(value);
			return;

		case SPR603E_TBU_R:
		case SPR603E_TBU_W: /* special 603e case */
			ppc_write_timebase_h(value);
			return;

		case SPR603E_HID0:			ppc.hid0 = value; return;
		case SPR603E_HID1:			ppc.hid1 = value; return;
		case SPR603E_HID2:			ppc.hid2 = value; return;

		case SPR603E_DSISR:			ppc.dsisr = value; return;
		case SPR603E_DAR:			ppc.dar = value; return;
		case SPR603E_EAR:			ppc.ear = value; return;
		case SPR603E_DMISS:			ppc.dmiss = value; return;
		case SPR603E_DCMP:			ppc.dcmp = value; return;
		case SPR603E_HASH1:			ppc.hash1 = value; return;
		case SPR603E_HASH2:			ppc.hash2 = value; return;
		case SPR603E_IMISS:			ppc.imiss = value; return;
		case SPR603E_ICMP:			ppc.icmp = value; return;
		case SPR603E_RPA:			ppc.rpa = value; return;

		case SPR603E_IBAT0L:		ppc.ibat[0].l = value; return;
		case SPR603E_IBAT0U:		ppc.ibat[0].u = value; return;
		case SPR603E_IBAT1L:		ppc.ibat[1].l = value; return;
		case SPR603E_IBAT1U:		ppc.ibat[1].u = value; return;
		case SPR603E_IBAT2L:		ppc.ibat[2].l = value; return;
		case SPR603E_IBAT2U:		ppc.ibat[2].u = value; return;
		case SPR603E_IBAT3L:		ppc.ibat[3].l = value; return;
		case SPR603E_IBAT3U:		ppc.ibat[3].u = value; return;
		case SPR603E_DBAT0L:		ppc.dbat[0].l = value; return;
		case SPR603E_DBAT0U:		ppc.dbat[0].u = value; return;
		case SPR603E_DBAT1L:		ppc.dbat[1].l = value; return;
		case SPR603E_DBAT1U:		ppc.dbat[1].u = value; return;
		case SPR603E_DBAT2L:		ppc.dbat[2].l = value; return;
		case SPR603E_DBAT2U:		ppc.dbat[2].u = value; return;
		case SPR603E_DBAT3L:		ppc.dbat[3].l = value; return;
		case SPR603E_DBAT3U:		ppc.dbat[3].u = value; return;

		case SPR603E_SDR1:
			ppc.sdr1 = value;
			return;

		case SPR603E_IABR:			ppc.iabr = value; return;
	}

	ErrorLog("PowerPC wrote to an invalid register. Halting emulation until reset.");
	DebugLog("ppc: set_spr: unknown spr %d (%03X) !\n", spr, spr);
	ppc.fatalError = true;
	ppc.interrupt_pending |= 0x8;
}

static INLINE UINT32 ppc_get_spr(int spr)
{
	switch(spr)
	{
		case SPR_LR:		return LR;
		case SPR_CTR:		return CTR;
		case SPR_XER:		return XER;
		case SPR_SRR0:		return ppc.srr0;
		case SPR_SRR1:		return ppc.srr1;
		case SPR_SPRG0:		return ppc.sprg[0];
		case SPR_SPRG1:		return ppc.sprg[1];
		case SPR_SPRG2:		return ppc.sprg[2];
		case SPR_SPRG3:		return ppc.sprg[3];
		case SPR_PVR:		return ppc.pvr;
		case SPR603E_TBL_R:
			DebugLog("ppc: get_spr: TBL_R\n");
			break;

		case SPR603E_TBU_R:
			DebugLog("ppc: get_spr: TBU_R\n");
			break;

		case SPR603E_TBL_W:		return (UINT32)(ppc_read_timebase());
		case SPR603E_TBU_W:		return (UINT32)(ppc_read_timebase() >> 32);
		case SPR603E_HID0:		return ppc.hid0;
		case SPR603E_HID1:		return ppc.hid1;
		case SPR603E_HID2:		return ppc.hid2;
		case SPR603E_DEC:		return read_decrementer();
		case SPR603E_SDR1:		return ppc.sdr1;
		case SPR603E_DSISR:		return ppc.dsisr;
		case SPR603E_DAR:		return ppc.dar;
		case SPR603E_EAR:		return ppc.ear;
		case SPR603E_DMISS:		return ppc.dmiss;
		case SPR603E_DCMP:		return ppc.dcmp;
		case SPR603E_HASH1:		return ppc.hash1;
		case SPR603E_HASH2:		return ppc.hash2;
		case SPR603E_IMISS:		return ppc.imiss;
		case SPR603E_ICMP:		return ppc.icmp;
		case SPR603E_RPA:		return ppc.rpa;
		case SPR603E_IBAT0L:	return ppc.ibat[0].l;
		case SPR603E_IBAT0U:	return ppc.ibat[0].u;
		case SPR603E_IBAT1L:	return ppc.ibat[1].l;
		case SPR603E_IBAT1U:	return ppc.ibat[1].u;
		case SPR603E_IBAT2L:	return ppc.ibat[2].l;
		case SPR603E_IBAT2U:	return ppc.ibat[2].u;
		case SPR603E_IBAT3L:	return ppc.ibat[3].l;
		case SPR603E_IBAT3U:	return ppc.ibat[3].u;
		case SPR603E_DBAT0L:	return ppc.dbat[0].l;
		case SPR603E_DBAT0U:	return ppc.dbat[0].u;
		case SPR603E_DBAT1L:	return ppc.dbat[1].l;
		case SPR603E_DBAT1U:	return ppc.dbat[1].u;
		case SPR603E_DBAT2L:	return ppc.dbat[2].l;
		case SPR603E_DBAT2U:	return ppc.dbat[2].u;
		case SPR603E_DBAT3L:	return ppc.dbat[3].l;
		case SPR603E_DBAT3U:	return ppc.dbat[3].u;
	}

	ErrorLog("PowerPC read from an invalid register. Halting emulation until reset.");
	DebugLog("ppc: get_spr: unknown spr %d (%03X) !\n", spr, spr);
	ppc.fatalError = true;
	ppc.interrupt_pending |= 0x8;
	return 0;
}

static INLINE void ppc_set_msr(UINT32 value)
{
	if( value & (MSR_ILE | MSR_LE) )
	{
		ErrorLog("PowerPC entered an unemulated mode. Halting emulation until reset.");
		DebugLog("ppc: set_msr: little_endian mode not supported !\n");
		ppc.fatalError = true;
		ppc.interrupt_pending |= 0x8;
	}

	MSR = value;

	ppc603_check_interrupts();
}

static INLINE UINT32 ppc_get_msr(void)
{
	return MSR;
}

static INLINE UINT32 ppc_get_cr(void)
{
	return CR(0) << 28 | CR(1) << 24 | CR(2) << 20 | CR(3) << 16 | CR(4) << 12 | CR(5) << 8 | CR(6) << 4 | CR(7);
}

/***********************************************************************/

static void (* optable19[1024])(UINT32);
static void (* optable31[1024])(UINT32);
static void (* optable59[1024])(UINT32);
static void (* optable63[1024])(UINT32);
static void (* optable[64])(UINT32);

/* Handler of any opcode: the table of its primary code, indexed by the masked extended code */
static struct
{
	void (** handlers)(UINT32);
	UINT32 mask;
} opgroup[64];

#define DISPATCH_OPCODE(opcode)	(opgroup[(opcode) >> 26].handlers[((opcode) >> 1) & opgroup[(opcode) >> 26].mask](opcode))

/* True while a JIT-compiled block is executing (set/cleared around blk->fn()
 * in ppc_execute). Used by ppc_set_irq_line to avoid calling ppc603_check_interrupts()
 * mid-block, which would corrupt MSR[EE] and npc before the block returns. */
static bool s_jit_executing = false;
static bool s_ppc_jit_enabled = true;

/* Cached outside ppc struct so it survives ppc_base_init()'s memset. */
static void *s_jit_ram_base = NULL;

void ppc603_exception(int exception)
{
	ppc.jit_exit = 1;

	switch( exception )
	{
		case EXCEPTION_IRQ:		/* External Interrupt */
			if( ppc_get_msr() & MSR_EE ) {
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = msr & 0xff73;

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0500;
				else
					ppc.npc = 0x00000000 | 0x0500;

				/* MAME has this: ppc.interrupt_pending &= ~0x1; */
				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_DECREMENTER:		/* Decrementer overflow exception */
			if( ppc_get_msr() & MSR_EE ) {
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = msr & 0xff73;

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0900;
				else
					ppc.npc = 0x00000000 | 0x0900;

				ppc.interrupt_pending &= ~0x2;

				/* Prevent the JIT's "icount <= dec_trigger_cycle" check (necessarily a <=
				 * rather than the interpreter's exact ==, since icount advances in
				 * block-sized steps) from re-firing every block for the rest of this
				 * execution slot. Once delivered, dec_trigger_cycle is stale -- icount
				 * has already dropped below it and stays there -- so without this it
				 * would re-trigger immediately after the handler reloads DEC and
				 * re-enables EE, looping forever in the decrementer handler. A fresh
				 * trigger is computed on the next ppc_execute() call. */
				ppc.dec_trigger_cycle = 0x7fffffff;

				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_TRAP:			/* Program exception / Trap */
			{
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.pc;
				SRR1 = (msr & 0xff73) | 0x20000;	/* 0x20000 = TRAP bit */

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0700;
				else
					ppc.npc = 0x00000000 | 0x0700;
				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_SYSTEM_CALL:		/* System call */
			{
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = (msr & 0xff73);

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0c00;
				else
					ppc.npc = 0x00000000 | 0x0c00;
				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_SMI:
			if( ppc_get_msr() & MSR_EE ) {
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = msr & 0xff73;

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x1400;
				else
					ppc.npc = 0x00000000 | 0x1400;

				ppc.interrupt_pending &= ~0x4;
				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_DSI:
			{
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = msr & 0xff73;

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0300;
				else
					ppc.npc = 0x00000000 | 0x0300;

				ppc.interrupt_pending &= ~0x4;
				ppc_change_pc(ppc.npc);
			}
			break;

		case EXCEPTION_ISI:
			{
				UINT32 msr = ppc_get_msr();

				SRR0 = ppc.npc;
				SRR1 = msr & 0xff73;

				msr &= ~(MSR_POW | MSR_EE | MSR_PR | MSR_FP | MSR_FE0 | MSR_SE | MSR_BE | MSR_FE1 | MSR_IR | MSR_DR | MSR_RI);
				if( msr & MSR_ILE )
					msr |= MSR_LE;
				else
					msr &= ~MSR_LE;
				ppc_set_msr(msr);

				if( msr & MSR_IP )
					ppc.npc = 0xfff00000 | 0x0400;
				else
					ppc.npc = 0x00000000 | 0x0400;

				ppc.interrupt_pending &= ~0x4;
				ppc_change_pc(ppc.npc);
			}
			break;

		default:
			ErrorLog("PowerPC triggered an unknown exception. Emulation halted until reset.");
			DebugLog("PowerPC triggered an unknown exception (%d).\n", exception);
			ppc.fatalError = true;
			ppc.interrupt_pending |= 0x8;   /* mirror for JIT chained-epilogue fast check */
			break;
	}
}

static void ppc603_check_interrupts(void)
{
	if (MSR & MSR_EE)
	{
		if (ppc.interrupt_pending != 0)
		{
			if (ppc.interrupt_pending & 0x1)
			{
				ppc603_exception(EXCEPTION_IRQ);
			}
			else if (ppc.interrupt_pending & 0x2)
			{
				ppc603_exception(EXCEPTION_DECREMENTER);
			}
			else if (ppc.interrupt_pending & 0x4)
			{
				ppc603_exception(EXCEPTION_SMI);
			}
		}
	}
}

void ppc_shutdown(void)
{
#ifdef PPC_JIT
	jit_shutdown();
#endif
}

void ppc_reset(void)
{
	ppc.fatalError = false;	/* reset the fatal error flag */

	ppc.pc = ppc.npc = 0xfff00100;

	ppc_set_msr(0x40);
	ppc_change_pc(ppc.pc);

	ppc.hid0 = 1;

	ppc.interrupt_pending = 0;

	ppc.tb = 0;
	ppc.timer_frac = 0;
	DEC = 0xffffffff;
	ppc.total_cycles = 0;
	ppc.cur_cycles = 0;
	ppc.icount = 0;

#ifdef PPC_JIT
	jit_flush();
#endif
}

/* Called by JIT for instructions it doesn't handle inline.
 * Caller sets ppc.pc and ppc.npc before calling. */
void ppc_dispatch_opcode(UINT32 opcode)
{
	DISPATCH_OPCODE(opcode);
}

int ppc_execute(int cycles)
{
	UINT32 opcode;
	bool jit_done = false;
	int executed;

	ppc.cur_cycles = cycles;
	ppc.icount = cycles;
	ppc.tb_base_icount = cycles + ppc.timer_frac;
	ppc.dec_base_icount = cycles + ppc.timer_frac;

	/* Check if decrementer exception occurs during execution (exception occurs after decrementer
	 * has passed through zero) */
	if ((UINT32)(ppc.dec_base_icount / ppc.timer_ratio) > DEC)
		ppc.dec_trigger_cycle = ppc.dec_base_icount - ((1 + DEC) * ppc.timer_ratio);
	else
		ppc.dec_trigger_cycle = 0x7fffffff;

	ppc_change_pc(ppc.npc);

	ppc603_check_interrupts();

#ifdef PPC_JIT_ARM64
	/* Look up or compile a block and execute it. The interpreter below takes over
	 * where the JIT is not available. */
	if (s_ppc_jit_enabled && jit_init())
	{
		while (ppc.icount > 0 && !ppc.fatalError)
		{
			jit_block_fn block = jit_get_block(ppc.npc);
			if (!block)
				break;	/* could not be compiled */

			s_jit_executing = true;
			block(&ppc);	/* runs the block and those chained to it; updates pc, npc and icount */
			s_jit_executing = false;

			/* Per-block decrementer and interrupt check.
			 * External IRQs (e.g. SCSI SCRIPTS completion via CIRQ::Assert) must be
			 * processed within one block of being asserted, otherwise the CPU can race
			 * ahead and clear the status register that gates the IRQ handler's decision
			 * (e.g. SCSI ISTAT bit 0 cleared by a subsequent DSTAT read), causing the
			 * game to lock up permanently with the wrong CR state.
			 * dec_trigger_cycle == 0x7fffffff is the sentinel meaning "no DEC
			 * overflow this execution slot."  The <= form is needed (instead of
			 * == like the interpreter) because icount advances in block-sized
			 * steps and may skip over the exact trigger value.  Guard against
			 * the sentinel so DEC doesn't fire on every single dispatch. */
			if (ppc.dec_trigger_cycle != 0x7fffffff && ppc.icount <= ppc.dec_trigger_cycle)
			{
				/* Only raise DEC when interrupts are enabled. With EE=0 the trigger
				 * stays active (dec_trigger_cycle unchanged) so it fires at the first
				 * block boundary after the game re-enables EE via mtmsr. */
				if (MSR & MSR_EE)
					ppc.interrupt_pending |= 0x2;
			}
			if (ppc.interrupt_pending != 0)
				ppc603_check_interrupts();
		}
		ppc_change_pc(ppc.npc);
		jit_done = ppc.icount <= 0 || ppc.fatalError;
	}
#endif

	while (!jit_done && ppc.icount > 0 && !ppc.fatalError)
	{
#ifdef PPC_JIT_BLOCKS
		/* Blocks, for as long as whole ones fit; then, or for what there is no
		 * block for, an instruction below. Not while the opcode pointer is not
		 * where npc is (it has run off the end of a region). */
		if (s_ppc_jit_enabled && jit_init()
				&& ppc.npc - ppc.cur_fetch.start <= ppc.cur_fetch.end - ppc.cur_fetch.start
				&& ppc.op == &ppc.cur_fetch.ptr[(ppc.npc - ppc.cur_fetch.start) / 4]
				&& jit_run(&ppc))
		{
			if (ppc.icount <= 0 || ppc.fatalError)
				break;
			ppc_change_pc(ppc.npc);
		}
#endif
		ppc.pc = ppc.npc;

		opcode = *ppc.op++;	/* Supermodel byte reverses each aligned word (converting them to little endian) so they can be fetched directly */
		ppc.npc = ppc.pc + 4;

		DISPATCH_OPCODE(opcode);

		ppc.icount--;

		if (ppc.icount == ppc.dec_trigger_cycle)
		{
			ppc.interrupt_pending |= 0x2;
			ppc603_check_interrupts();
		}

	}

	/* Update timebase and decrementer.  Both are updated at same rate as specified by timer_ratio. */
	ppc.timer_frac = ((ppc.tb_base_icount - ppc.icount) % ppc.timer_ratio);
	ppc.tb += ((ppc.tb_base_icount - ppc.icount) / ppc.timer_ratio);
	DEC -= ((ppc.dec_base_icount - ppc.icount) / ppc.timer_ratio);

	executed = cycles - ppc.icount;
	ppc.total_cycles += executed;
	ppc.cur_cycles = 0;
	ppc.icount = 0;
	ppc.tb_base_icount = 0;
	ppc.dec_base_icount = 0;
	return executed;
}

/********************************************************************/

/* PowerPC common opcodes */

static void ppc_unimplemented(UINT32 op)
{
	ErrorLog("PowerPC hit an unimplemented instruction. Halting emulation until reset.");
	DebugLog("PowerPC encountered an unimplemented opcode %08X at %08X\n", op, ppc.pc);
	ppc.fatalError = true;
	ppc.interrupt_pending |= 0x8;
}

static void ppc_addx(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);

	REG(RT) = ra + rb;

	if( OEBIT ) {
		SET_ADD_OV(REG(RT), ra, rb);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_addcx(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);

	REG(RT) = ra + rb;

	SET_ADD_CA(REG(RT), ra, rb);

	if( OEBIT ) {
		SET_ADD_OV(REG(RT), ra, rb);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_addex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);
	UINT32 carry = ppc.xer_ca;
	UINT32 tmp;

	tmp = rb + carry;
	REG(RT) = ra + tmp;

	if( ADD_CA(tmp, rb, carry) || ADD_CA(REG(RT), ra, tmp) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();

	if( OEBIT ) {
		SET_ADD_OV(REG(RT), ra, rb);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_addi(UINT32 op)
{
	UINT32 i = SIMM16;
	UINT32 a = RA;

	if( a )
		i += REG(a);

	REG(RT) = i;
}

static void ppc_addic(UINT32 op)
{
	UINT32 i = SIMM16;
	UINT32 ra = REG(RA);

	REG(RT) = ra + i;

	if( ADD_CA(REG(RT), ra, i) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();
}

static void ppc_addic_rc(UINT32 op)
{
	UINT32 i = SIMM16;
	UINT32 ra = REG(RA);

	REG(RT) = ra + i;

	if( ADD_CA(REG(RT), ra, i) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();

	SET_CR0(REG(RT));
}

static void ppc_addis(UINT32 op)
{
	UINT32 i = UIMM16 << 16;
	UINT32 a = RA;

	if( a )
		i += REG(a);

	REG(RT) = i;
}

static void ppc_addmex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 carry = ppc.xer_ca;
	UINT32 tmp;

	tmp = ra + carry;
	REG(RT) = tmp + -1;

	if( ADD_CA(tmp, ra, carry) || ADD_CA(REG(RT), tmp, -1) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();

	if( OEBIT ) {
		SET_ADD_OV(REG(RT), ra, carry - 1);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_addzex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 carry = ppc.xer_ca;

	REG(RT) = ra + carry;

	if( ADD_CA(REG(RT), ra, carry) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();

	if( OEBIT ) {
		SET_ADD_OV(REG(RT), ra, carry);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_andx(UINT32 op)
{
	REG(RA) = REG(RS) & REG(RB);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_andcx(UINT32 op)
{
	REG(RA) = REG(RS) & ~REG(RB);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_andi_rc(UINT32 op)
{
	UINT32 i = UIMM16;

	REG(RA) = REG(RS) & i;

	SET_CR0(REG(RA));
}

static void ppc_andis_rc(UINT32 op)
{
	UINT32 i = UIMM16 << 16;

	REG(RA) = REG(RS) & i;

	SET_CR0(REG(RA));
}

static void ppc_bx(UINT32 op)
{
	INT32 li = op & 0x3fffffc;
	if( li & 0x2000000 )
		li |= 0xfc000000;

	ppc.npc = li;

	if( !AABIT ) {
		ppc.npc += ppc.pc;
	}

	if( LKBIT ) {
		LR = ppc.pc + 4;
	}

	ppc_change_pc(ppc.npc);
}

static void ppc_bcx(UINT32 op)
{
	int condition = check_condition_code(BO, BI);

	if( LKBIT ) {
		LR = ppc.pc + 4;
	}

	if( condition ) {
		ppc.npc = SIMM16 & ~0x3;
		if( !AABIT )
			ppc.npc += ppc.pc;

		ppc_change_pc(ppc.npc);
	}
}

static void ppc_bcctrx(UINT32 op)
{
	int condition = check_condition_code(BO, BI);

	if( condition ) {
		ppc.npc = CTR & ~0x3;
		ppc_change_pc(ppc.npc);
	}

	if( LKBIT ) {
		LR = ppc.pc + 4;
	}
}

static void ppc_bclrx(UINT32 op)
{
	int condition = check_condition_code(BO, BI);

	if( condition ) {
		ppc.npc = LR & ~0x3;
		ppc_change_pc(ppc.npc);
	}

	if( LKBIT ) {
		LR = ppc.pc + 4;
	}
}

static void ppc_cmp(UINT32 op)
{
	INT32 ra = REG(RA);
	INT32 rb = REG(RB);

	CR(CRFD) = CR_COMPARE(ra, rb);
}

static void ppc_cmpi(UINT32 op)
{
	INT32 ra = REG(RA);
	INT32 i = SIMM16;

	CR(CRFD) = CR_COMPARE(ra, i);
}

static void ppc_cmpl(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);

	CR(CRFD) = CR_COMPARE(ra, rb);
}

static void ppc_cmpli(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 i = UIMM16;

	CR(CRFD) = CR_COMPARE(ra, i);
}

static void ppc_cntlzw(UINT32 op)
{
	UINT32 v = REG(RT);
	int n = 32;

	if( v ) {
		n = 0;
		if( !(v & 0xffff0000) ) { n += 16; v <<= 16; }
		if( !(v & 0xff000000) ) { n += 8; v <<= 8; }
		if( !(v & 0xf0000000) ) { n += 4; v <<= 4; }
		if( !(v & 0xc0000000) ) { n += 2; v <<= 2; }
		if( !(v & 0x80000000) ) n++;
	}

	REG(RA) = n;

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_crand(UINT32 op)
{
	int bit = RT;
	int b = CRBIT(RA) & CRBIT(RB);
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_crandc(UINT32 op)
{
	int bit = RT;
	int b = CRBIT(RA) & (CRBIT(RB) ^ 0x1);
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_creqv(UINT32 op)
{
	int bit = RT;
	int b = (CRBIT(RA) ^ CRBIT(RB)) ^ 0x1;
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_crnand(UINT32 op)
{
	int bit = RT;
	int b = (CRBIT(RA) & CRBIT(RB)) ^ 0x1;
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_crnor(UINT32 op)
{
	int bit = RT;
	int b = (CRBIT(RA) | CRBIT(RB)) ^ 0x1;
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_cror(UINT32 op)
{
	int bit = RT;
	int b = CRBIT(RA) | CRBIT(RB);
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_crorc(UINT32 op)
{
	int bit = RT;
	int b = CRBIT(RA) | (CRBIT(RB) ^ 0x1);
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_crxor(UINT32 op)
{
	int bit = RT;
	int b = CRBIT(RA) ^ CRBIT(RB);
	if( b )
		CR(bit / 4) |= _BIT(3-(bit % 4));
	else
		CR(bit / 4) &= ~_BIT(3-(bit % 4));
}

static void ppc_dcbf(UINT32 op)
{

}

static void ppc_dcbi(UINT32 op)
{

}

static void ppc_dcbst(UINT32 op)
{

}

static void ppc_dcbt(UINT32 op)
{

}

static void ppc_dcbtst(UINT32 op)
{

}

static void ppc_dcbz(UINT32 op)
{
	/* TODO (verified via spec, not from MAME): should zero the 32-byte cache block containing (rA|0)+rB. Left a no-op until a game is known
	 * to use it, as a wrong implementation would clear memory */
}

static void ppc_divwx(UINT32 op)
{
	if( REG(RB) == 0 && REG(RA) < 0x80000000 )
	{
		REG(RT) = 0;
		if( OEBIT ) {
			XER |= XER_SO | XER_OV;
		}
	}
	else if( REG(RB) == 0 || (REG(RB) == 0xffffffff && REG(RA) == 0x80000000) )
	{
		REG(RT) = 0xffffffff;
		if( OEBIT ) {
			XER |= XER_SO | XER_OV;
		}
	}
	else
	{
		REG(RT) = (INT32)REG(RA) / (INT32)REG(RB);
		if( OEBIT ) {
			XER &= ~XER_OV;
		}
	}

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_divwux(UINT32 op)
{
	if( REG(RB) == 0 )
	{
		REG(RT) = 0;
		if( OEBIT ) {
			XER |= XER_SO | XER_OV;
		}
	}
	else
	{
		REG(RT) = (UINT32)REG(RA) / (UINT32)REG(RB);
		if( OEBIT ) {
			XER &= ~XER_OV;
		}
	}

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_eieio(UINT32 op)
{

}

static void ppc_eqvx(UINT32 op)
{
	REG(RA) = ~(REG(RS) ^ REG(RB));

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_extsbx(UINT32 op)
{
	REG(RA) = (INT32)(INT8)REG(RS);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_extshx(UINT32 op)
{
	REG(RA) = (INT32)(INT16)REG(RS);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_icbi(UINT32 op)
{

}

static void ppc_isync(UINT32 op)
{

}

static void ppc_lbz(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (UINT32)READ8(ea);
}

static void ppc_lbzu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	REG(RT) = (UINT32)READ8(ea);
	REG(RA) = ea;
}

static void ppc_lbzux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	REG(RT) = (UINT32)READ8(ea);
	REG(RA) = ea;
}

static void ppc_lbzx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (UINT32)READ8(ea);
}

static void ppc_lha(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (INT32)(INT16)READ16(ea);
}

static void ppc_lhau(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	REG(RT) = (INT32)(INT16)READ16(ea);
	REG(RA) = ea;
}

static void ppc_lhaux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	REG(RT) = (INT32)(INT16)READ16(ea);
	REG(RA) = ea;
}

static void ppc_lhax(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (INT32)(INT16)READ16(ea);
}

static void ppc_lhbrx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT16 w;

	if( RA != 0 )
		ea += REG(RA);

	w = READ16(ea);
	REG(RT) = (UINT32)BYTE_REVERSE16(w);
}

static void ppc_lhz(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (UINT32)READ16(ea);
}

static void ppc_lhzu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	REG(RT) = (UINT32)READ16(ea);
	REG(RA) = ea;
}

static void ppc_lhzux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	REG(RT) = (UINT32)READ16(ea);
	REG(RA) = ea;
}

static void ppc_lhzx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = (UINT32)READ16(ea);
}

static void ppc_lmw(UINT32 op)
{
	int r = RT;
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	while( r <= 31 )
	{
		REG(r) = READ32(ea);
		ea += 4;
		r++;
	}
}

static void ppc_lswi(UINT32 op)
{
	int n, r, i;
	UINT32 ea = (RA != 0) ? REG(RA) : 0;

	n = (RB == 0) ? 32 : RB;

	r = RT - 1;
	i = 0;

	while(n > 0)
	{
		if (i == 0) {
			r = (r + 1) % 32;
			REG(r) = 0;
		}
		REG(r) |= ((READ8(ea) & 0xff) << (24 - i));
		i += 8;
		if (i == 32) {
			i = 0;
		}
		ea++;
		n--;
	}
}

static void ppc_lswx(UINT32 op)
{
	int n, r, i;
	UINT32 ea = REG(RB);
	if(RA != 0)
		ea += REG(RA);

	n = ppc.xer & 0x7f;

	r = RT - 1;
	i = 0;

	while(n > 0)
	{
		if (i == 0) {
			r = (r + 1) % 32;
			REG(r) = 0;
		}
		REG(r) |= ((READ8(ea) & 0xff) << (24 - i));
		i += 8;
		if (i == 32) {
			i = 0;
		}
		ea++;
		n--;
	}
}

static void ppc_lwarx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	ppc.reserved_address = ea;
	ppc.reserved = 1;

	REG(RT) = READ32(ea);
}

static void ppc_lwbrx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 w;

	if( RA != 0 )
		ea += REG(RA);

	w = READ32(ea);
	REG(RT) = BYTE_REVERSE32(w);
}

static void ppc_lwz(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = READ32(ea);
}

static void ppc_lwzu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	REG(RT) = READ32(ea);
	REG(RA) = ea;
}

static void ppc_lwzux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	REG(RT) = READ32(ea);
	REG(RA) = ea;
}

static void ppc_lwzx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	REG(RT) = READ32(ea);
}

static void ppc_mcrf(UINT32 op)
{
	CR(RT >> 2) = CR(RA >> 2);
}

static void ppc_mcrxr(UINT32 op)
{
	CR(RT >> 2) = (XER >> 28) & 0x0F;
	XER &= ~0xf0000000;
	ppc.xer_ca = 0;
}

static void ppc_mfcr(UINT32 op)
{
	REG(RT) = ppc_get_cr();
}

static void ppc_mfmsr(UINT32 op)
{
	REG(RT) = ppc_get_msr();
}

static void ppc_mfspr(UINT32 op)
{
	REG(RT) = ppc_get_spr(SPR);
}

static void ppc_mtcrf(UINT32 op)
{
	int fxm = FXM;
	int t = RT;

	if( fxm & 0x80 )	CR(0) = (REG(t) >> 28) & 0xf;
	if( fxm & 0x40 )	CR(1) = (REG(t) >> 24) & 0xf;
	if( fxm & 0x20 )	CR(2) = (REG(t) >> 20) & 0xf;
	if( fxm & 0x10 )	CR(3) = (REG(t) >> 16) & 0xf;
	if( fxm & 0x08 )	CR(4) = (REG(t) >> 12) & 0xf;
	if( fxm & 0x04 )	CR(5) = (REG(t) >> 8) & 0xf;
	if( fxm & 0x02 )	CR(6) = (REG(t) >> 4) & 0xf;
	if( fxm & 0x01 )	CR(7) = (REG(t) >> 0) & 0xf;
}

static void ppc_mtmsr(UINT32 op)
{
	ppc_set_msr(REG(RS));
}

static void ppc_mtspr(UINT32 op)
{
	ppc_set_spr(SPR, REG(RS));
}

static void ppc_mulhwx(UINT32 op)
{
	INT64 ra = (INT64)(INT32)REG(RA);
	INT64 rb = (INT64)(INT32)REG(RB);

	REG(RT) = (UINT32)((ra * rb) >> 32);

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_mulhwux(UINT32 op)
{
	UINT64 ra = (UINT64)REG(RA);
	UINT64 rb = (UINT64)REG(RB);

	REG(RT) = (UINT32)((ra * rb) >> 32);

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_mulli(UINT32 op)
{
	REG(RT) = REG(RA) * (UINT32)SIMM16;	/* verified via spec, not from MAME: unsigned, as signed overflow is undefined */
}

static void ppc_mullwx(UINT32 op)
{
	INT64 ra = (INT64)(INT32)REG(RA);
	INT64 rb = (INT64)(INT32)REG(RB);
	INT64 r;

	r = ra * rb;
	REG(RT) = (UINT32)r;

	if( OEBIT ) {
		XER &= ~XER_OV;

		if( r != (INT64)(INT32)r )
			XER |= XER_OV | XER_SO;
	}

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_nandx(UINT32 op)
{
	REG(RA) = ~(REG(RS) & REG(RB));

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_negx(UINT32 op)
{
	REG(RT) = 0 - REG(RA);	/* verified via spec, not from MAME: unsigned, as -INT_MIN is undefined */

	if( OEBIT ) {
		if( REG(RT) == 0x80000000 )
			XER |= XER_OV | XER_SO;
		else
			XER &= ~XER_OV;
	}

	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_norx(UINT32 op)
{
	REG(RA) = ~(REG(RS) | REG(RB));

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_orx(UINT32 op)
{
	REG(RA) = REG(RS) | REG(RB);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_orcx(UINT32 op)
{
	REG(RA) = REG(RS) | ~REG(RB);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_ori(UINT32 op)
{
	REG(RA) = REG(RS) | UIMM16;
}

static void ppc_oris(UINT32 op)
{
	REG(RA) = REG(RS) | (UIMM16 << 16);
}

static void ppc_rfi(UINT32 op)
{
	UINT32 msr;
	ppc.npc = ppc_get_spr(SPR_SRR0) & 0xFFFFFFFC;	/* from MAME: rfi ignores SRR0[30:31] */
	msr = ppc_get_spr(SPR_SRR1);	/* TODO: like MAME, restore only the MSR bits 0x87C0FFFF from SRR1 (check against the 603e manual) */
	ppc_set_msr( msr );

	ppc_change_pc(ppc.npc);
}

static void ppc_rlwimix(UINT32 op)
{
	UINT32 r;
	UINT32 mask = GET_ROTATE_MASK(MB, ME);
	UINT32 rs = REG(RS);
	int sh = SH;

	r = (rs << sh) | (rs >> ((32-sh) & 31));	/* verified via spec, not from MAME: & 31, as a shift by 32 (sh = 0) is undefined */
	REG(RA) = (REG(RA) & ~mask) | (r & mask);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_rlwinmx(UINT32 op)
{
	UINT32 r;
	UINT32 mask = GET_ROTATE_MASK(MB, ME);
	UINT32 rs = REG(RS);
	int sh = SH;

	r = (rs << sh) | (rs >> ((32-sh) & 31));	/* verified via spec, not from MAME: & 31, as a shift by 32 (sh = 0) is undefined */
	REG(RA) = r & mask;

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_rlwnmx(UINT32 op)
{
	UINT32 r;
	UINT32 mask = GET_ROTATE_MASK(MB, ME);
	UINT32 rs = REG(RS);
	int sh = REG(RB) & 0x1f;

	r = (rs << sh) | (rs >> ((32-sh) & 31));	/* verified via spec, not from MAME: & 31, as a shift by 32 (sh = 0) is undefined */
	REG(RA) = r & mask;

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_sc(UINT32 op)
{
	ppc603_exception(EXCEPTION_SYSTEM_CALL);
}

static void ppc_slwx(UINT32 op)
{
	int sh = REG(RB) & 0x3f;

	if( sh > 31 ) {
		REG(RA) = 0;
	}
	else {
		REG(RA) = REG(RS) << sh;
	}

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_srawx(UINT32 op)
{
	int sh = REG(RB) & 0x3f;
	UINT32 rs = REG(RS);	/* verified via spec, not from MAME: rA may be rS, so read it before writing rA */

	SET_XER_CA_CLR();

	if( sh > 31 ) {
		if (rs & 0x80000000)
			REG(RA) = 0xffffffff;
		else
			REG(RA) = 0;
		if( REG(RA) )
			SET_XER_CA_SET();
	}
	else {
		REG(RA) = (INT32)rs >> sh;
		if (((INT32)rs < 0) && (rs & BITMASK_0(sh)))
			SET_XER_CA_SET();
	}

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_srawix(UINT32 op)
{
	int sh = SH;

	SET_XER_CA_CLR();
	if( ((INT32)(REG(RS)) < 0) && (REG(RS) & BITMASK_0(sh)) )
		SET_XER_CA_SET();

	REG(RA) = (INT32)(REG(RS)) >> sh;

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_srwx(UINT32 op)
{
	int sh = REG(RB) & 0x3f;

	if( sh > 31 ) {
		REG(RA) = 0;
	}
	else {
		REG(RA) = REG(RS) >> sh;
	}

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_stb(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	WRITE8(ea, (UINT8)REG(RS));
}

static void ppc_stbu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	WRITE8(ea, (UINT8)REG(RS));
	REG(RA) = ea;
}

static void ppc_stbux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	WRITE8(ea, (UINT8)REG(RS));
	REG(RA) = ea;
}

static void ppc_stbx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	WRITE8(ea, (UINT8)REG(RS));
}

static void ppc_sth(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	WRITE16(ea, (UINT16)REG(RS));
}

static void ppc_sthbrx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT16 w;

	if( RA != 0 )
		ea += REG(RA);

	w = REG(RS);
	WRITE16(ea, (UINT16)BYTE_REVERSE16(w));
}

static void ppc_sthu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	WRITE16(ea, (UINT16)REG(RS));
	REG(RA) = ea;
}

static void ppc_sthux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	WRITE16(ea, (UINT16)REG(RS));
	REG(RA) = ea;
}

static void ppc_sthx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	WRITE16(ea, (UINT16)REG(RS));
}

static void ppc_stmw(UINT32 op)
{
	UINT32 ea = SIMM16;
	int r = RS;

	if( RA != 0 )
		ea += REG(RA);

	while( r <= 31 )
	{
		WRITE32(ea, REG(r));
		ea += 4;
		r++;
	}
}

static void ppc_stswi(UINT32 op)
{
	int n, r, i;
	UINT32 ea = (RA != 0) ? REG(RA) : 0;

	n = (RB == 0) ? 32 : RB;

	r = RT - 1;
	i = 0;

	while(n > 0)
	{
		if (i == 0) {
			r = (r + 1) % 32;
		}
		WRITE8(ea, (REG(r) >> (24-i)) & 0xff);
		i += 8;
		if (i == 32) {
			i = 0;
		}
		ea++;
		n--;
	}
}

static void ppc_stswx(UINT32 op)
{
	int n, r, i;
	UINT32 ea = REG(RB);
	if (RA != 0)
		ea += REG(RA);

	n = ppc.xer & 0x7f;

	r = RT - 1;
	i = 0;

	while(n > 0)
	{
		if (i == 0) {
			r = (r + 1) % 32;
		}
		WRITE8(ea, (REG(r) >> (24-i)) & 0xff);
		i += 8;
		if (i == 32) {
			i = 0;
		}
		ea++;
		n--;
	}
}

static void ppc_stw(UINT32 op)
{
	UINT32 ea = SIMM16;

	if( RA != 0 )
		ea += REG(RA);

	WRITE32(ea, REG(RS));
}

static void ppc_stwbrx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 w;

	if( RA != 0 )
		ea += REG(RA);

	w = REG(RS);
	WRITE32(ea, BYTE_REVERSE32(w));
}

static void ppc_stwcx_rc(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	if( ppc.reserved ) {
		WRITE32(ea, REG(RS));

		ppc.reserved = 0;
		ppc.reserved_address = 0;

		CR(0) = 0x2;	/* set EQ to indicate success */
	} else {
		CR(0) = 0;
	}

	if (XER & XER_SO)
		CR(0) |= 0x1;
}

static void ppc_stwu(UINT32 op)
{
	UINT32 ea = REG(RA) + SIMM16;

	WRITE32(ea, REG(RS));
	REG(RA) = ea;
}

static void ppc_stwux(UINT32 op)
{
	UINT32 ea = REG(RA) + REG(RB);

	WRITE32(ea, REG(RS));
	REG(RA) = ea;
}

static void ppc_stwx(UINT32 op)
{
	UINT32 ea = REG(RB);

	if( RA != 0 )
		ea += REG(RA);

	WRITE32(ea, REG(RS));
}

static void ppc_subfx(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);
	REG(RT) = rb - ra;

	if( OEBIT ) {
		SET_SUB_OV(REG(RT), rb, ra);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_subfcx(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);
	REG(RT) = rb - ra;

	SET_SUB_CA(REG(RT), rb, ra);

	if( OEBIT ) {
		SET_SUB_OV(REG(RT), rb, ra);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_subfex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 rb = REG(RB);
	UINT32 carry = ppc.xer_ca;
	UINT32 r = ~ra + carry;
	REG(RT) = rb + r;

	SET_ADD_CA(r, ~ra, carry);		/* step 1 carry */
	if( REG(RT) < r )				/* step 2 carry */
		SET_XER_CA_SET();

	if( OEBIT ) {
		SET_SUB_OV(REG(RT), rb, ra);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_subfic(UINT32 op)
{
	UINT32 i = SIMM16;
	UINT32 ra = REG(RA);

	REG(RT) = i - ra;

	SET_SUB_CA(REG(RT), i, ra);
}

static void ppc_subfmex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 carry = ppc.xer_ca;
	UINT32 r = ~ra + carry;
	REG(RT) = r - 1;

	SET_ADD_CA(r, ~ra, carry);		/* step 1 carry (verified via spec, not from MAME: was SET_SUB_CA, but ~ra + carry is an add) */
	if( REG(RT) < r )
		SET_XER_CA_SET();			/* step 2 carry */

	if( OEBIT ) {
		SET_SUB_OV(REG(RT), -1, ra);
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_subfzex(UINT32 op)
{
	UINT32 ra = REG(RA);
	UINT32 carry = ppc.xer_ca;

	REG(RT) = ~ra + carry;

	SET_ADD_CA(REG(RT), ~ra, carry);

	if( OEBIT ) {
		SET_SUB_OV(REG(RT), 0, ra);	/* verified via spec, not from MAME: rD may be rA, so use the saved rA */
	}
	if( RCBIT ) {
		SET_CR0(REG(RT));
	}
}

static void ppc_sync(UINT32 op)
{

}

static void ppc_tw(UINT32 op)
{
	int exception = 0;
	INT32 a = REG(RA);
	INT32 b = REG(RB);
	int to = RT;

	if(( (a < b) && (to & 0x10) ) ||
	   ( (a > b) && (to & 0x08) ) ||
	   ( (a == b) && (to & 0x04) ) ||
	   ( ((UINT32)a < (UINT32)b) && (to & 0x02) ) ||
	   ( ((UINT32)a > (UINT32)b) && (to & 0x01) )) {
		exception = 1;
	}

	if (exception) {
		ppc603_exception(EXCEPTION_TRAP);
	}
}

static void ppc_twi(UINT32 op)
{
	int exception = 0;
	INT32 a = REG(RA);
	INT32 i = SIMM16;
	int to = RT;

	if(( (a < i) && (to & 0x10) ) ||
	   ( (a > i) && (to & 0x08) ) ||
	   ( (a == i) && (to & 0x04) ) ||
	   ( ((UINT32)a < (UINT32)i) && (to & 0x02) ) ||
	   ( ((UINT32)a > (UINT32)i) && (to & 0x01) )) {
		exception = 1;
	}

	if (exception) {
		ppc603_exception(EXCEPTION_TRAP);
	}
}

static void ppc_xorx(UINT32 op)
{
	REG(RA) = REG(RS) ^ REG(RB);

	if( RCBIT ) {
		SET_CR0(REG(RA));
	}
}

static void ppc_xori(UINT32 op)
{
	REG(RA) = REG(RS) ^ UIMM16;
}

static void ppc_xoris(UINT32 op)
{
	REG(RA) = REG(RS) ^ (UIMM16 << 16);
}

static void ppc_invalid(UINT32 op)
{
	ErrorLog("PowerPC hit an invalid instruction. Halting emulation until reset.");
	DebugLog("ppc: Invalid opcode %08X PC : %X, %08X\n", op, ppc.pc, ppc.npc);
	ppc.fatalError = true;
	ppc.interrupt_pending |= 0x8;
}

#define DOUBLE_SIGN		(0x8000000000000000ULL)
#define DOUBLE_EXP		(0x7ff0000000000000ULL)
#define DOUBLE_FRAC		(0x000fffffffffffffULL)
#define DOUBLE_ZERO		(0ULL)

/*
  Floating point operations.
*/

/* the following operations/functions CAN BREAK if fast math compiler options (i.e. finite math only) are enabled.
 * std::isnan is definetly ignored by GCC/clang then, and there are even fancier compiler heuristics that
 * can detect the bit fiddling ops to detect infinity, nan and denorms and then even may ignore these!
 * (the latter currently (2024) the case in non-production/experimental clang builds) */
static INLINE bool is_nan_double(FPR x)
{
	return (x.id & (DOUBLE_EXP | DOUBLE_FRAC)) > DOUBLE_EXP;
}

static INLINE bool is_qnan_double(FPR x)
{
	UINT64 expfrac = (x.id & (DOUBLE_EXP | DOUBLE_FRAC));
	return (expfrac >= (DOUBLE_EXP | 0x0008000000000000ULL));
}

static INLINE bool is_snan_double(FPR x)
{
	/* (DOUBLE_EXP, DOUBLE_EXP | quiet bit), both ends excluded */
	return (x.id & (DOUBLE_EXP | DOUBLE_FRAC)) - (DOUBLE_EXP + 1) < 0x0007ffffffffffffULL;
}

static INLINE bool is_infinity_double(FPR x)
{
	return ((x.id & (DOUBLE_EXP | DOUBLE_FRAC)) == DOUBLE_EXP);
}

static INLINE bool is_denormalized_double(FPR x)
{
	UINT64 expfrac = (x.id & (DOUBLE_EXP | DOUBLE_FRAC));
	return ((expfrac > 0) && (expfrac <= DOUBLE_FRAC));
}

static INLINE bool sign_double(FPR x)
{
	return (x.id >> 63);
}

/* in theory the following 2 functions require compiler options to work correctly
 * -frounding-math for GCC
 * GCC and clang can show weird behavior nevertheless according to various threads on the net
 * /fp:strict for MS Visual Studio/C++
 * here we use a set of pragmas at the beginning of the file instead (to steer selective behavior for just this file)
 *
 * unknown if any games actually change this, at least its extremely rare for Model3 */

/* we just 'cache' FE_TONEAREST, as other math functions that are called
 * by other code inbetween PPC emulation could be influenced in a bad way,
 * as these may expect FE_TONEAREST to be set */
#ifdef _MSC_VER
__declspec(noinline)
#else
__attribute__((noinline))
#endif
static void ppc_run_rounded(void (*handler)(UINT32), UINT32 op)
{
	static const int rounding_mode[4] = {FE_TONEAREST,FE_TOWARDZERO,FE_UPWARD,FE_DOWNWARD};

	fesetround(rounding_mode[ppc.fpscr & 3]);
	handler(op);
	fesetround(FE_TONEAREST);
}

/* Defines a handler that depends on the rounding mode. The whole operation is
 * handed over if the mode is not nearest, so that the common case makes no
 * calls and does not have to save registers */
#define FP_ROUNDED_OP(name)						\
	static INLINE void name##_body(UINT32 op);	\
	static void name(UINT32 op)					\
	{											\
		if ((ppc.fpscr & 3) != 0)				\
			ppc_run_rounded(name##_body, op);	\
		else									\
			name##_body(op);					\
	}											\
	static INLINE void name##_body(UINT32 op)

/* TODO (verified via spec, not from MAME): these set only FX, not VXSNAN (0x01000000) itself or the VX summary bit */
#define SET_VXSNAN(a, b)    if (is_snan_double(a) || is_snan_double(b)) ppc.fpscr |= 0x80000000
#define SET_VXSNAN_1(c)     if (is_snan_double(c)) ppc.fpscr |= 0x80000000

static INLINE void set_fprf(FPR f)
{
	UINT32 fprf;

	/* see page 3-30, 3-31 */

	if ((((f.id >> 52) - 1) & 0x7ff) < 0x7fe)	/* normalized, by far the most common */
	{
		fprf = 0x04 << sign_double(f);
	}
	else if (is_qnan_double(f))
	{
		fprf = 0x11;
	}
	else if (is_infinity_double(f))
	{
		if (sign_double(f))		/* -INF */
			fprf = 0x09;
		else					/* +INF */
			fprf = 0x05;
	}
	else if (is_denormalized_double(f))
	{
		if (sign_double(f))		/* -Denormalized */
			fprf = 0x18;
		else					/* +Denormalized */
			fprf = 0x14;
	}
	else    /* Zero */
	{
		if (sign_double(f))		/* -Zero */
			fprf = 0x12;
		else					/* +Zero */
			fprf = 0x02;
	}

	ppc.fpscr &= ~0x0001f000;
	ppc.fpscr |= (fprf << 12);
}

static void ppc_lfs(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	if(a)
		ea += REG(a);

	f.i = READ32(ea);
	FPR(t).fd = (double)(f.f);
}

static void ppc_lfsu(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	ea += REG(a);

	f.i = READ32(ea);
	FPR(t).fd = (double)(f.f);

	REG(a) = ea;
}

static void ppc_lfd(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;

	if(a)
		ea += REG(a);

	FPR(t).id = READ64(ea);
}

static void ppc_lfdu(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 d = RD;

	ea += REG(a);

	FPR(d).id = READ64(ea);

	REG(a) = ea;
}

static void ppc_stfs(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	if(a)
		ea += REG(a);

	f.f = (float)(FPR(t).fd);
	WRITE32(ea, f.i);
}

static void ppc_stfsu(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	ea += REG(a);

	f.f = (float)(FPR(t).fd);
	WRITE32(ea, f.i);

	REG(a) = ea;
}

static void ppc_stfd(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;

	if(a)
		ea += REG(a);

	WRITE64(ea, FPR(t).id);
}

static void ppc_stfdu(UINT32 op)
{
	UINT32 ea = SIMM16;
	UINT32 a = RA;
	UINT32 t = RT;

	ea += REG(a);

	WRITE64(ea, FPR(t).id);

	REG(a) = ea;
}

static void ppc_lfdux(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 d = RD;

	ea += REG(a);

	FPR(d).id = READ64(ea);

	REG(a) = ea;
}

static void ppc_lfdx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 d = RD;

	if(a)
		ea += REG(a);

	FPR(d).id = READ64(ea);
}

static void ppc_lfsux(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	ea += REG(a);

	f.i = READ32(ea);
	FPR(t).fd = (double)(f.f);

	REG(a) = ea;
}

static void ppc_lfsx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	if(a)
		ea += REG(a);

	f.i = READ32(ea);
	FPR(t).fd = (double)(f.f);
}

static void ppc_mfsr(UINT32 op)
{
	UINT32 sr = (op >> 16) & 15;
	UINT32 t = RT;

	CHECK_SUPERVISOR();

	REG(t) = ppc.sr[sr];
}

static void ppc_mfsrin(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_SUPERVISOR();

	REG(t) = ppc.sr[REG(b) >> 28];
}

static void ppc_mftb(UINT32 op)
{
	UINT32 x = SPRF;

	switch(x)
	{
		case 268:	REG(RT) = (UINT32)(ppc_read_timebase()); break;
		case 269:	REG(RT) = (UINT32)(ppc_read_timebase() >> 32); break;
		default:
			ErrorLog("PowerPC read from an invalid register. Halting emulation until reset.");
			DebugLog("ppc: Invalid timebase register %d at %08X\n", x, ppc.pc);
			ppc.fatalError = true;
			ppc.interrupt_pending |= 0x8;
			break;
	}
}

static void ppc_mtsr(UINT32 op)
{
	UINT32 sr = (op >> 16) & 15;
	UINT32 t = RT;

	CHECK_SUPERVISOR();

	ppc.sr[sr] = REG(t);
}

static void ppc_mtsrin(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_SUPERVISOR();

	ppc.sr[REG(b) >> 28] = REG(t);
}

static void ppc_dcba(UINT32 op)
{
	/* TODO: Cache not emulated so this opcode doesn't need to be implemented */
}

static void ppc_stfdux(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;

	ea += REG(a);

	WRITE64(ea, FPR(t).id);

	REG(a) = ea;
}

static void ppc_stfdx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;

	if(a)
		ea += REG(a);

	WRITE64(ea, FPR(t).id);
}

static void ppc_stfiwx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;

	if(a)
		ea += REG(a);

	WRITE32(ea, (UINT32)FPR(t).id);
}

static void ppc_stfsux(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	ea += REG(a);

	f.f = (float)(FPR(t).fd);
	WRITE32(ea, f.i);

	REG(a) = ea;
}

static void ppc_stfsx(UINT32 op)
{
	UINT32 ea = REG(RB);
	UINT32 a = RA;
	UINT32 t = RT;
	FPR32 f;

	if(a)
		ea += REG(a);

	f.f = (float)(FPR(t).fd);

	WRITE32(ea, f.i);
}

static void ppc_tlbia(UINT32 op)
{
	/* TODO: TLB not emulated so this opcode doesn't need to implemented */
}

static void ppc_tlbie(UINT32 op)
{
	/* TODO: TLB not emulated so this opcode doesn't need to implemented */
}

static void ppc_tlbsync(UINT32 op)
{
	/* TODO: TLB not emulated so this opcode doesn't need to implemented */
}

static void ppc_eciwx(UINT32 op)
{
	ppc_unimplemented(op);
}

static void ppc_ecowx(UINT32 op)
{
	ppc_unimplemented(op);
}

static void ppc_fabsx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	FPR(t).id = FPR(b).id & ~DOUBLE_SIGN;

	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_faddx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = FPR(a).fd + FPR(b).fd;

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fcmpo(UINT32 op)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = (RT >> 2);
	UINT32 c;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	if(is_nan_double(FPR(a)) || is_nan_double(FPR(b)))
	{
		UINT32 newexc;

		c = 1; /* OX */
		/* from MAME (ppccom_fcmp_vx), without its update of VX and FEX */
		newexc = 0;
		if(is_snan_double(FPR(a)) || is_snan_double(FPR(b))) {
			newexc |= 0x01000000; /* VXSNAN */
			if(!(ppc.fpscr & 0x00000080)) /* VE */
				newexc |= 0x00080000; /* VXVC */
		}
		else {
			/* unordered without an SNaN case, such as QNaN */
			newexc |= 0x00080000; /* VXVC */
		}
		if(newexc & ~ppc.fpscr)
			ppc.fpscr |= 0x80000000; /* FX */
		ppc.fpscr |= newexc;
	}
	else if(FPR(a).fd < FPR(b).fd){
		c = 8; /* FX */
	}
	else if(FPR(a).fd > FPR(b).fd){
		c = 4; /* FEX */
	}
	else {
		c = 2; /* VX */
	}

	CR(t) = c;

	/* TODO: like MAME, set only FPCC (0x0000F000) and leave the C bit (0x00010000) alone
	 * Enabled by Bart */
	ppc.fpscr &= ~0x0001F000;
	ppc.fpscr |= (c << 12);
}

static void ppc_fcmpu(UINT32 op)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = (RT >> 2);
	UINT32 c;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	if(is_nan_double(FPR(a)) || is_nan_double(FPR(b)))
	{
		c = 1; /* OX */
		if(is_snan_double(FPR(a)) || is_snan_double(FPR(b))) {
			ppc.fpscr |= 0x01000000; /* VXSNAN */
		}
	}
	else if(FPR(a).fd < FPR(b).fd){
		c = 8; /* FX */
	}
	else if(FPR(a).fd > FPR(b).fd){
		c = 4; /* FEX */
	}
	else {
		c = 2; /* VX */
	}

	CR(t) = c;

	/* TODO: like MAME, set only FPCC (0x0000F000) and leave the C bit (0x00010000) alone */
	ppc.fpscr &= ~0x0001F000;
	ppc.fpscr |= (c << 12);
}

static void ppc_fctiwx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;
	double r = 0.0;

	/* TODO: fix FPSCR flags FX,VXSNAN,VXCVI */

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	switch(ppc.fpscr & 3)
	{
		case 0: r = nearbyint(FPR(b).fd); break;
		case 1: r = trunc(FPR(b).fd); break;
		case 2: r = ceil(FPR(b).fd); break;
		case 3: r = floor(FPR(b).fd); break;
	}

	/* verified via spec, not from MAME: clamp as double, as converting NaN or out-of-range values to an integer is undefined (x86 and ARM differ).
	 * NaN is tested on the bits, as fast math may drop std::isnan */
	if(r < -2147483648.0 || (FPR(b).id & (DOUBLE_EXP | DOUBLE_FRAC)) > DOUBLE_EXP)	/* or NaN */
	{
		FPR(t).id = (INT64)((INT32)0x80000000);
		/* FPSCR[FR] = 1
		 * FPSCR[FI] = 1
		 * FPSCR[XX] = 1 */
	}
	else if(r > 2147483647.0)
	{
		FPR(t).id = (INT64)((INT32)0x7FFFFFFF);
		/* FPSCR[FR] = 0
		 * FPSCR[FI] = 1
		 * FPSCR[XX] = 1 */
	}
	else
	{
		FPR(t).id = (UINT32)(INT32)r;
		/* FPSCR[FR] = t.iw > t.fd
		 * FPSCR[FI] = t.iw == t.fd
		 * FPSCR[XX] = ? */
	}

	/* FPSCR[FPRF] = undefined (leave it as is) */
	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fctiwzx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;
	double r;

	/* TODO: fix FPSCR flags FX,VXSNAN,VXCVI */

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));
	r = trunc(FPR(b).fd);

	/* verified via spec, not from MAME: clamp as double, as converting NaN or out-of-range values to an integer is undefined (x86 and ARM differ).
	 * NaN is tested on the bits, as fast math may drop std::isnan */
	if(r < -2147483648.0 || (FPR(b).id & (DOUBLE_EXP | DOUBLE_FRAC)) > DOUBLE_EXP)	/* or NaN */
	{
		FPR(t).id = (INT64)((INT32)0x80000000);
		/* FPSCR[FR] = 1
		 * FPSCR[FI] = 1
		 * FPSCR[XX] = 1 */
	}
	else if(r > 2147483647.0)
	{
		FPR(t).id = (INT64)((INT32)0x7FFFFFFF);
		/* FPSCR[FR] = 0
		 * FPSCR[FI] = 1
		 * FPSCR[XX] = 1 */

	}
	else
	{
		FPR(t).id = (UINT32)(INT32)r;
		/* FPSCR[FR] = t.iw > t.fd
		 * FPSCR[FI] = t.iw == t.fd
		 * FPSCR[XX] = ? */
	}

	/* FPSCR[FPRF] = undefined (leave it as is) */
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fdivx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = FPR(a).fd / FPR(b).fd;

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fmrx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	FPR(t).fd = FPR(b).fd;

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fnabsx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	FPR(t).id = FPR(b).id | DOUBLE_SIGN;

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fnegx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	FPR(t).id = FPR(b).id ^ DOUBLE_SIGN;

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_frspx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	FPR(t).fd = (float)FPR(b).fd;	/* TODO (verified via spec, not from MAME): ignores FPSCR[RN] (always rounds to nearest) */

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_frsqrtex)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	FPR(t).fd = 1.0 / sqrt(FPR(b).fd);  /* verify this */

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fsqrtx)
{
	/* NOTE: PPC603e doesn't support this opcode */
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	FPR(t).fd = sqrt(FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fsubx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = FPR(a).fd - FPR(b).fd;

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mffsx(UINT32 op)
{
	FPR(RT).id = (UINT32)ppc.fpscr;

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mtfsb0x(UINT32 op)
{
	UINT32 crbD;

	crbD = (op >> 21) & 0x1F;

	if (crbD != 1 && crbD != 2) /* these bits cannot be explicitly cleared */
		ppc.fpscr &= ~(1 << (31 - crbD));

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mtfsb1x(UINT32 op)
{
	UINT32 crbD;

	crbD = (op >> 21) & 0x1F;

	if (crbD != 1 && crbD != 2) /* these bits cannot be explicitly cleared */
		ppc.fpscr |= (1 << (31 - crbD));

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mtfsfx(UINT32 op)
{
	UINT32 b = RB;
	UINT32 f = ppc_field_xlat[FM] & ~(FPSCR_FEX | FPSCR_VX);	/* verified via spec, not from MAME (which sets them): FEX and VX are not set from frB */

	/* verified via spec, not from MAME: replace only the selected fields (was: OR in all of frB, whatever FM) */
	ppc.fpscr = (ppc.fpscr & ~f) | ((UINT32)(FPR(b).id) & f);
	/* TODO (verified via spec, not from MAME): FEX and VX should be recomputed from the new exception and enable bits (also in mtfsfi) */

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mtfsfix(UINT32 op)
{
    UINT32 crfd = CRFD;
    UINT32 imm = (op >> 12) & 0xF;
    UINT32 mask;

    /*
     * According to the manual:
     *
     * If bits 0 and 3 of FPSCR are to be modified, they take the immediate
     * value specified. Bits 1 and 2 (FEX and VX) are set according to the
     * "usual rule" and not from IMM[1-2].
     *
     * The "usual rule" is not emulated, so these bits simply aren't modified
     * at all here.
     */

    crfd = (7 - crfd) * 4;  /* calculate LSB position of field */

    /* verified via spec, not from MAME: write only the selected field (for field 0, imm was also ORed into the RN bits, and FEX and VX set from it) */
    mask = 0xf << crfd;
    if (crfd == 28)         /* field containing FEX and VX is special... */
        mask &= ~(FPSCR_FEX | FPSCR_VX);    /* bits 1 and 2 of FPSCR must not be altered */

    ppc.fpscr &= ~mask;                 /* clear field */
    ppc.fpscr |= (imm << crfd) & mask;  /* insert new data */

	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_mcrfs(UINT32 op)
{
	UINT32 crfs, f;
	crfs = CRFA;

	f = ppc.fpscr >> ((7 - crfs) * 4);	/* get crfS field from FPSCR */
	f &= 0xf;

	switch(crfs)	/* determine which exception bits to clear in FPSCR */
	{
		case 0:		/* FX, OX */
			ppc.fpscr &= ~0x90000000;
			break;
		case 1:		/* UX, ZX, XX, VXSNAN */
			ppc.fpscr &= ~0x0f000000;
			break;
		case 2:		/* VXISI, VXIDI, VXZDZ, VXIMZ */
			ppc.fpscr &= ~0x00F00000;
			break;
		case 3:		/* VXVC */
			ppc.fpscr &= ~0x00080000;
			break;
		case 5:		/* VXSOFT, VXSQRT, VXCVI */
			ppc.fpscr &= ~0x00000700;
			break;
		default:
			break;
	}

	CR(CRFD) = f;
}

FP_ROUNDED_OP(ppc_faddsx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = (float)(FPR(a).fd + FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fdivsx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = (float)(FPR(a).fd / FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fresx)
{
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	/* On the 603 fres behaves the same as fdivs RT, 1.0, RB */
	FPR(t).fd = (float)(1.0 / FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fsqrtsx)
{
	/* NOTE: This opcode is not supported in PPC603e */
	UINT32 b = RB;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN_1(FPR(b));

	FPR(t).fd = (float)(sqrt(FPR(b).fd));

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fsubsx)
{
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));

	FPR(t).fd = (float)(FPR(a).fd - FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmaddx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = ((FPR(a).fd * FPR(c).fd) + FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmsubx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = ((FPR(a).fd * FPR(c).fd) - FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmulx)
{
	UINT32 c = RC;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(c));

	FPR(t).fd = (FPR(a).fd * FPR(c).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fnmaddx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (-((FPR(a).fd * FPR(c).fd) + FPR(b).fd));

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fnmsubx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (-((FPR(a).fd * FPR(c).fd) - FPR(b).fd));

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

static void ppc_fselx(UINT32 op)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	FPR(t).fd = (is_nan_double(FPR(a)) || FPR(a).fd < 0.0) ? FPR(b).fd : FPR(c).fd; /* do not just sign check, as -0.0 also counts as +0.0 */

	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmaddsx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (float)((FPR(a).fd * FPR(c).fd) + FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmsubsx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (float)((FPR(a).fd * FPR(c).fd) - FPR(b).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fmulsx)
{
	UINT32 c = RC;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();
	SET_VXSNAN(FPR(a), FPR(c));

	FPR(t).fd = (float)(FPR(a).fd * FPR(c).fd);

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fnmaddsx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (float)(-((FPR(a).fd * FPR(c).fd) + FPR(b).fd));

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

FP_ROUNDED_OP(ppc_fnmsubsx)
{
	UINT32 c = RC;
	UINT32 b = RB;
	UINT32 a = RA;
	UINT32 t = RT;

	CHECK_FPU_AVAILABLE();

	SET_VXSNAN(FPR(a), FPR(b));
	SET_VXSNAN_1(FPR(c));

	FPR(t).fd = (float)(-((FPR(a).fd * FPR(c).fd) - FPR(b).fd));

	set_fprf(FPR(t));
	if( RCBIT ) {
		SET_CR1();
	}
}

static PPC_OPCODE ppc_opcode_common[] =
{
	/*code  subcode         handler             */
	{ 31,	266,			ppc_addx			},
	{ 31,	266 | 512,		ppc_addx			},
	{ 31,	10,				ppc_addcx			},
	{ 31,	10 | 512,		ppc_addcx			},
	{ 31,	138,			ppc_addex			},
	{ 31,	138 | 512,		ppc_addex			},
	{ 14,	-1,				ppc_addi			},
	{ 12,	-1,				ppc_addic			},
	{ 13,	-1,				ppc_addic_rc		},
	{ 15,	-1,				ppc_addis			},
	{ 31,	234,			ppc_addmex			},
	{ 31,	234 | 512,		ppc_addmex			},
	{ 31,	202,			ppc_addzex			},
	{ 31,	202 | 512,		ppc_addzex			},
	{ 31,	28,				ppc_andx			},
	{ 31,	28 | 512,		ppc_andx			},
	{ 31,	60,				ppc_andcx			},
	{ 28,	-1,				ppc_andi_rc			},
	{ 29,	-1,				ppc_andis_rc		},
	{ 18,	-1,				ppc_bx				},
	{ 16,	-1,				ppc_bcx				},
	{ 19,	528,			ppc_bcctrx			},
	{ 19,	16,				ppc_bclrx			},
	{ 31,	0,				ppc_cmp				},
	{ 11,	-1,				ppc_cmpi			},
	{ 31,	32,				ppc_cmpl			},
	{ 10,	-1,				ppc_cmpli			},
	{ 31,	26,				ppc_cntlzw			},
	{ 19,	257,			ppc_crand			},
	{ 19,	129,			ppc_crandc			},
	{ 19,	289,			ppc_creqv			},
	{ 19,	225,			ppc_crnand			},
	{ 19,	33,				ppc_crnor			},
	{ 19,	449,			ppc_cror			},
	{ 19,	417,			ppc_crorc			},
	{ 19,	193,			ppc_crxor			},
	{ 31,	86,				ppc_dcbf			},
	{ 31,	470,			ppc_dcbi			},
	{ 31,	54,				ppc_dcbst			},
	{ 31,	278,			ppc_dcbt			},
	{ 31,	246,			ppc_dcbtst			},
	{ 31,	1014,			ppc_dcbz			},
	{ 31,	491,			ppc_divwx			},
	{ 31,	491 | 512,		ppc_divwx			},
	{ 31,	459,			ppc_divwux			},
	{ 31,	459 | 512,		ppc_divwux			},
	{ 31,	854,			ppc_eieio			},
	{ 31,	284,			ppc_eqvx			},
	{ 31,	954,			ppc_extsbx			},
	{ 31,	922,			ppc_extshx			},
	{ 31,	982,			ppc_icbi			},
	{ 19,	150,			ppc_isync			},
	{ 34,	-1,				ppc_lbz				},
	{ 35,	-1,				ppc_lbzu			},
	{ 31,	119,			ppc_lbzux			},
	{ 31,	87,				ppc_lbzx			},
	{ 42,	-1,				ppc_lha				},
	{ 43,	-1,				ppc_lhau			},
	{ 31,	375,			ppc_lhaux			},
	{ 31,	343,			ppc_lhax			},
	{ 31,	790,			ppc_lhbrx			},
	{ 40,	-1,				ppc_lhz				},
	{ 41,	-1,				ppc_lhzu			},
	{ 31,	311,			ppc_lhzux			},
	{ 31,	279,			ppc_lhzx			},
	{ 46,	-1,				ppc_lmw				},
	{ 31,	597,			ppc_lswi			},
	{ 31,	533,			ppc_lswx			},
	{ 31,	20,				ppc_lwarx			},
	{ 31,	534,			ppc_lwbrx			},
	{ 32,	-1,				ppc_lwz				},
	{ 33,	-1,				ppc_lwzu			},
	{ 31,	55,				ppc_lwzux			},
	{ 31,	23,				ppc_lwzx			},
	{ 19,	0,				ppc_mcrf			},
	{ 31,	512,			ppc_mcrxr			},
	{ 31,	19,				ppc_mfcr			},
	{ 31,	83,				ppc_mfmsr			},
	{ 31,	339,			ppc_mfspr			},
	{ 31,	144,			ppc_mtcrf			},
	{ 31,	146,			ppc_mtmsr			},
	{ 31,	467,			ppc_mtspr			},
	{ 31,	75,				ppc_mulhwx			},
	{ 31,	11,				ppc_mulhwux			},
	{ 7,	-1,				ppc_mulli			},
	{ 31,	235,			ppc_mullwx			},
	{ 31,	235 | 512,		ppc_mullwx			},
	{ 31,	476,			ppc_nandx			},
	{ 31,	104,			ppc_negx			},
	{ 31,	104 | 512,		ppc_negx			},
	{ 31,	124,			ppc_norx			},
	{ 31,	444,			ppc_orx				},
	{ 31,	412,			ppc_orcx			},
	{ 24,	-1,				ppc_ori				},
	{ 25,	-1,				ppc_oris			},
	{ 19,	50,				ppc_rfi				},
	{ 20,	-1,				ppc_rlwimix			},
	{ 21,	-1,				ppc_rlwinmx			},
	{ 23,	-1,				ppc_rlwnmx			},
	{ 17,	-1,				ppc_sc				},
	{ 31,	24,				ppc_slwx			},
	{ 31,	792,			ppc_srawx			},
	{ 31,	824,			ppc_srawix			},
	{ 31,	536,			ppc_srwx			},
	{ 38,	-1,				ppc_stb				},
	{ 39,	-1,				ppc_stbu			},
	{ 31,	247,			ppc_stbux			},
	{ 31,	215,			ppc_stbx			},
	{ 44,	-1,				ppc_sth				},
	{ 31,	918,			ppc_sthbrx			},
	{ 45,	-1,				ppc_sthu			},
	{ 31,	439,			ppc_sthux			},
	{ 31,	407,			ppc_sthx			},
	{ 47,	-1,				ppc_stmw			},
	{ 31,	725,			ppc_stswi			},
	{ 31,	661,			ppc_stswx			},
	{ 36,	-1,				ppc_stw				},
	{ 31,	662,			ppc_stwbrx			},
	{ 31,	150,			ppc_stwcx_rc		},
	{ 37,	-1,				ppc_stwu			},
	{ 31,	183,			ppc_stwux			},
	{ 31,	151,			ppc_stwx			},
	{ 31,	40,				ppc_subfx			},
	{ 31,	40 | 512,		ppc_subfx			},
	{ 31,	8,				ppc_subfcx			},
	{ 31,	8 | 512,		ppc_subfcx			},
	{ 31,	136,			ppc_subfex			},
	{ 31,	136 | 512,		ppc_subfex			},
	{ 8,	-1,				ppc_subfic			},
	{ 31,	232,			ppc_subfmex			},
	{ 31,	232 | 512,		ppc_subfmex			},
	{ 31,	200,			ppc_subfzex			},
	{ 31,	200 | 512,		ppc_subfzex			},
	{ 31,	598,			ppc_sync			},
	{ 31,	4,				ppc_tw				},
	{ 3,	-1,				ppc_twi				},
	{ 31,	316,			ppc_xorx			},
	{ 26,	-1,				ppc_xori			},
	{ 27,	-1,				ppc_xoris			}
};

/* Initialization and shutdown */

void ppc_base_init(void)
{
	int i,j;

	memset(&ppc, 0, sizeof(ppc));
	ppc.ram_ptr = (UINT8 *)s_jit_ram_base;   /* restore after memset */

	for( i=0; i < 64; i++ ) {
		optable[i] = ppc_invalid;
		opgroup[i].handlers = &optable[i];
		opgroup[i].mask = 0;
	}
	opgroup[19].handlers = optable19;
	opgroup[31].handlers = optable31;
	opgroup[59].handlers = optable59;
	opgroup[63].handlers = optable63;
	opgroup[19].mask = opgroup[31].mask = opgroup[59].mask = opgroup[63].mask = 0x3ff;
	for( i=0; i < 1024; i++ ) {
		optable19[i] = ppc_invalid;
		optable31[i] = ppc_invalid;
		optable59[i] = ppc_invalid;
		optable63[i] = ppc_invalid;
	}

	/* Fill the opcode tables */
	for( i=0; i < (int)(sizeof(ppc_opcode_common) / sizeof(PPC_OPCODE)); i++ ) {

		switch(ppc_opcode_common[i].code)
		{
			case 19:
				optable19[ppc_opcode_common[i].subcode] = ppc_opcode_common[i].handler;
				break;

			case 31:
				optable31[ppc_opcode_common[i].subcode] = ppc_opcode_common[i].handler;
				break;

			case 59:
			case 63:
				break;

			default:
				optable[ppc_opcode_common[i].code] = ppc_opcode_common[i].handler;
		}

	}

	/* Calculate rotate mask table */
	for( i=0; i < 32; i++ ) {
		for( j=0; j < 32; j++ ) {
			int mb = i;
			int me = j;
			UINT32 mask = ((UINT32)0xFFFFFFFF >> mb) ^ ((me >= 31) ? 0 : ((UINT32)0xFFFFFFFF >> (me + 1)));
			if( mb > me )
				mask = ~mask;

			ppc_rotate_mask[i][j] = mask;
		}
	}
}

void ppc_init(const PPC_CONFIG *config)
{
	int pll_config = 0;
	float multiplier;
	int i ;

	ppc_base_init() ;

	optable[48] = ppc_lfs;
	optable[49] = ppc_lfsu;
	optable[50] = ppc_lfd;
	optable[51] = ppc_lfdu;
	optable[52] = ppc_stfs;
	optable[53] = ppc_stfsu;
	optable[54] = ppc_stfd;
	optable[55] = ppc_stfdu;
	optable31[631] = ppc_lfdux;
	optable31[599] = ppc_lfdx;
	optable31[567] = ppc_lfsux;
	optable31[535] = ppc_lfsx;
	optable31[595] = ppc_mfsr;
	optable31[659] = ppc_mfsrin;
	optable31[371] = ppc_mftb;
	optable31[210] = ppc_mtsr;
	optable31[242] = ppc_mtsrin;
	optable31[758] = ppc_dcba;
	optable31[759] = ppc_stfdux;
	optable31[727] = ppc_stfdx;
	optable31[983] = ppc_stfiwx;
	optable31[695] = ppc_stfsux;
	optable31[663] = ppc_stfsx;
	optable31[370] = ppc_tlbia;
	optable31[306] = ppc_tlbie;
	optable31[566] = ppc_tlbsync;
	optable31[310] = ppc_eciwx;
	optable31[438] = ppc_ecowx;

	optable63[264] = ppc_fabsx;
	optable63[21] = ppc_faddx;
	optable63[32] = ppc_fcmpo;
	optable63[0] = ppc_fcmpu;
	optable63[14] = ppc_fctiwx;
	optable63[15] = ppc_fctiwzx;
	optable63[18] = ppc_fdivx;
	optable63[72] = ppc_fmrx;
	optable63[136] = ppc_fnabsx;
	optable63[40] = ppc_fnegx;
	optable63[12] = ppc_frspx;
	optable63[26] = ppc_frsqrtex;
	optable63[22] = ppc_fsqrtx;
	optable63[20] = ppc_fsubx;
	optable63[583] = ppc_mffsx;
	optable63[70] = ppc_mtfsb0x;
	optable63[38] = ppc_mtfsb1x;
	optable63[711] = ppc_mtfsfx;
	optable63[134] = ppc_mtfsfix;
	optable63[64] = ppc_mcrfs;

	optable59[21] = ppc_faddsx;
	optable59[18] = ppc_fdivsx;
	optable59[24] = ppc_fresx;
	optable59[22] = ppc_fsqrtsx;
	optable59[20] = ppc_fsubsx;

	for(i = 0; i < 32; i++)
	{
		optable63[i * 32 | 29] = ppc_fmaddx;
		optable63[i * 32 | 28] = ppc_fmsubx;
		optable63[i * 32 | 25] = ppc_fmulx;
		optable63[i * 32 | 31] = ppc_fnmaddx;
		optable63[i * 32 | 30] = ppc_fnmsubx;
		optable63[i * 32 | 23] = ppc_fselx;

		optable59[i * 32 | 29] = ppc_fmaddsx;
		optable59[i * 32 | 28] = ppc_fmsubsx;
		optable59[i * 32 | 25] = ppc_fmulsx;
		optable59[i * 32 | 31] = ppc_fnmaddsx;
		optable59[i * 32 | 30] = ppc_fnmsubsx;
	}

	for(i = 0; i < 256; i++)
	{
		ppc_field_xlat[i] =
			((i & 0x80) ? 0xF0000000 : 0) |
			((i & 0x40) ? 0x0F000000 : 0) |
			((i & 0x20) ? 0x00F00000 : 0) |
			((i & 0x10) ? 0x000F0000 : 0) |
			((i & 0x08) ? 0x0000F000 : 0) |
			((i & 0x04) ? 0x00000F00 : 0) |
			((i & 0x02) ? 0x000000F0 : 0) |
			((i & 0x01) ? 0x0000000F : 0);
	}

	ppc.pvr = config->pvr;

	multiplier = (float)((config->bus_frequency_multiplier >> 4) & 0xf) +
				 (float)(config->bus_frequency_multiplier & 0xf) / 10.0f;
	ppc.bus_freq_multiplier = (int)(multiplier * 2);

	/* tb and dec are incremented every four bus cycles, so calculate default timer ratio */
	ppc.timer_ratio = 2 * ppc.bus_freq_multiplier;

	switch (config->bus_frequency)
	{
		case BUS_FREQUENCY_16MHZ: ppc.cycles_per_second = (int)(multiplier * 16000000); break;
		case BUS_FREQUENCY_20MHZ: ppc.cycles_per_second = (int)(multiplier * 20000000); break;
		case BUS_FREQUENCY_25MHZ: ppc.cycles_per_second = (int)(multiplier * 25000000); break;
		case BUS_FREQUENCY_33MHZ: ppc.cycles_per_second = (int)(multiplier * 33000000); break;
		case BUS_FREQUENCY_40MHZ: ppc.cycles_per_second = (int)(multiplier * 40000000); break;
		case BUS_FREQUENCY_50MHZ: ppc.cycles_per_second = (int)(multiplier * 50000000); break;
		case BUS_FREQUENCY_60MHZ: ppc.cycles_per_second = (int)(multiplier * 60000000); break;
		case BUS_FREQUENCY_66MHZ: ppc.cycles_per_second = (int)(multiplier * 66000000); break;
		case BUS_FREQUENCY_75MHZ: ppc.cycles_per_second = (int)(multiplier * 75000000); break;
	}

	switch(config->pvr)
	{
		case PPC_MODEL_603E:	pll_config = mpc603e_pll_config[ppc.bus_freq_multiplier-1][config->bus_frequency]; break;
		case PPC_MODEL_603EV:	pll_config = mpc603ev_pll_config[ppc.bus_freq_multiplier-1][config->bus_frequency]; break;
		case PPC_MODEL_603R:	pll_config = mpc603r_pll_config[ppc.bus_freq_multiplier-1][config->bus_frequency]; break;
		default: break;
	}

	if (pll_config == -1)
	{
		/* ErrorLog("PPC: Invalid bus/multiplier combination (bus frequency = %d, multiplier = %1.1f)", config->bus_frequency, multiplier); */
	}

	ppc.hid1 = pll_config << 28;
}

void ppc_set_irq_line(int irqline)
{
	if (irqline)
	{
		ppc.interrupt_pending |= 0x1 | 0x8;  /* 0x8 triggers JIT fast-exit (chained epilogue CBNZ) */
		/* Guard: ppc603_check_interrupts() modifies MSR[EE] and npc via ppc603_exception().
		 * Calling it while a JIT block is mid-execution corrupts those fields before the block
		 * returns, leaving EE=0 so jit_done skips IRQ delivery permanently.
		 * When s_jit_executing is true the interrupt_pending bits above are sufficient:
		 * the chained epilogue's CBNZ exits the chain and jit_done delivers the interrupt safely. */
		if (!s_jit_executing)
			ppc603_check_interrupts();
	}
	else
	{
		ppc.interrupt_pending &= ~(0x1 | 0x8);
		if (ppc.fatalError) ppc.interrupt_pending |= 0x8;
	}
}

UINT32 ppc_get_pc(void)
{
	return ppc.pc;
}

void ppc_set_fetch(PPC_FETCH_REGION * fetch)
{
	ppc.fetch = fetch;
}

int ppc_get_cycles_per_sec(void)
{
	return ppc.cycles_per_second;
}

int ppc_get_bus_freq_multipler(void)
{
	return ppc.bus_freq_multiplier;
}

void ppc_set_timer_ratio(int ratio)
{
	ppc.timer_ratio = ratio;
}

void ppc_set_jit_enabled(bool enabled)
{
	s_ppc_jit_enabled = enabled;
}

/******************************************************************************
 Supermodel Interface
******************************************************************************/

void ppc_attach_bus(const bus_t *bus)
{
	ppc_bus = bus;
}

void ppc_set_ram_ptr(UINT8 *ram_base)	/* has to be called before anything is executed */
{
	s_jit_ram_base = ram_base;   /* survive future ppc_base_init() memsets */
	ppc.ram_ptr    = ram_base;
}

typedef struct {
	UINT16 offset;
	UINT16 size;
} PPC_STATE_FIELD;

#define STATE_FIELD(name)	{ (UINT16)offsetof(PPC_REGS, name), (UINT16)sizeof(((PPC_REGS *)0)->name) }

/* What a save state holds, in order */
static const PPC_STATE_FIELD ppc_state_fields[] =
{
	STATE_FIELD(icount),
	STATE_FIELD(cur_cycles),
	STATE_FIELD(total_cycles),
	STATE_FIELD(r),
	STATE_FIELD(pc),
	STATE_FIELD(npc),
	STATE_FIELD(lr),
	STATE_FIELD(ctr),
	STATE_FIELD(xer),
	STATE_FIELD(msr),
	STATE_FIELD(cr),
	STATE_FIELD(pvr),
	STATE_FIELD(srr0),
	STATE_FIELD(srr1),
	STATE_FIELD(srr2),
	STATE_FIELD(srr3),
	STATE_FIELD(hid0),
	STATE_FIELD(hid1),
	STATE_FIELD(hid2),
	STATE_FIELD(sdr1),
	STATE_FIELD(sprg),
	STATE_FIELD(dsisr),
	STATE_FIELD(dar),
	STATE_FIELD(ear),
	STATE_FIELD(dmiss),
	STATE_FIELD(dcmp),
	STATE_FIELD(hash1),
	STATE_FIELD(hash2),
	STATE_FIELD(imiss),
	STATE_FIELD(icmp),
	STATE_FIELD(rpa),
	STATE_FIELD(ibat),
	STATE_FIELD(dbat),
	STATE_FIELD(evpr),
	STATE_FIELD(exier),
	STATE_FIELD(exisr),
	STATE_FIELD(bear),
	STATE_FIELD(besr),
	STATE_FIELD(iocr),
	STATE_FIELD(br),
	STATE_FIELD(iabr),
	STATE_FIELD(esr),
	STATE_FIELD(iccr),
	STATE_FIELD(dccr),
	STATE_FIELD(pit),
	STATE_FIELD(pit_counter),
	STATE_FIELD(pit_int_enable),
	STATE_FIELD(tsr),
	STATE_FIELD(dbsr),
	STATE_FIELD(sgr),
	STATE_FIELD(pid),
	STATE_FIELD(reserved),
	STATE_FIELD(reserved_address),
	STATE_FIELD(external_int),
	STATE_FIELD(tb),
	STATE_FIELD(dec),
	STATE_FIELD(timer_frac),
	STATE_FIELD(fpscr),
	STATE_FIELD(fpr),
	STATE_FIELD(sr)
};

void ppc_save_state(blockfile_t *file)
{
	unsigned i;

	/* The recompiler only keeps the carry in xer_ca */
	ppc.xer = (ppc.xer & ~XER_CA) | ((UINT32)ppc.xer_ca << 29);

	blockfile_new_block(file, "PowerPC", "Src/CPU/PowerPC/ppc.cpp");
	for (i = 0; i < sizeof(ppc_state_fields) / sizeof(ppc_state_fields[0]); i++)
		blockfile_write(file, (const UINT8 *)&ppc + ppc_state_fields[i].offset, ppc_state_fields[i].size);
}

void ppc_load_state(blockfile_t *file)
{
	unsigned i;

	if (!blockfile_find_block(file, "PowerPC"))
	{
		ErrorLog("Unable to load PowerPC state. Save state file is corrupt.");
		return;
	}
	for (i = 0; i < sizeof(ppc_state_fields) / sizeof(ppc_state_fields[0]); i++)
		blockfile_read(file, (UINT8 *)&ppc + ppc_state_fields[i].offset, ppc_state_fields[i].size);
	ppc.xer_ca = (ppc.xer >> 29) & 1;
	ppc_change_pc(ppc.npc);
#ifdef PPC_JIT
	jit_flush();	/* the memory comes from the file as well */
#endif
}

void ppc_memory_written(UINT32 address, UINT32 size)
{
#ifdef PPC_JIT
	UINT32 page;
	if (!size)
		return;
	for (page = address >> 12; page <= (address + size - 1) >> 12; page++)
		jit_smc_write(page << 12);
#else
	(void)address;
	(void)size;
#endif
}

UINT32 ppc_get_lr(void)
{
	return ppc.lr;
}

#ifdef PPC_JIT

/* ---------------------------------------------------------------------------
 * JIT support functions
 * --------------------------------------------------------------------------- */

PPC_REGS *ppc_get_state(void)
{
	return &ppc;
}

void jit_sync_fetch(UINT32 pc)
{
	ppc_change_pc(pc);
}

UINT32 ppc_read_opcode_at(UINT32 pc)
{
	UINT32 offset = pc - ppc.cur_fetch.start;
	UINT32 range  = ppc.cur_fetch.end - ppc.cur_fetch.start;
	int i;
	if (offset <= range)
		return ppc.cur_fetch.ptr[offset / 4];
	for (i = 0; ppc.fetch[i].ptr != NULL; i++) {
		offset = pc - ppc.fetch[i].start;
		range  = ppc.fetch[i].end - ppc.fetch[i].start;
		if (offset <= range)
			return ppc.fetch[i].ptr[offset / 4];
	}
	return 0;
}

bool ppc_fetch_continues(UINT32 pc)
{
	int i;
	for (i = 0; ppc.fetch[i].ptr != NULL; i++)
	{
		const UINT32 offset = pc - ppc.fetch[i].start;
		const UINT32 range  = ppc.fetch[i].end - ppc.fetch[i].start;
		if (offset <= range)
			return range - offset >= 4;
	}
	return false;
}

void ppc_check_interrupts_jit(void)
{
	ppc603_check_interrupts();
}

/* Memory bridge functions: called directly by JIT-compiled blocks */
UINT32 jit_read8(UINT32 addr)             { return (UINT32)bus_read8(ppc_bus, addr); }
UINT32 jit_read16(UINT32 addr)            { return (UINT32)bus_read16(ppc_bus, addr); }
UINT32 jit_read32(UINT32 addr)            { return bus_read32(ppc_bus, addr); }
UINT64 jit_read64(UINT32 addr)            { return bus_read64(ppc_bus, addr); }
UINT32 jit_read_tbl(void)                 { return (UINT32)ppc_read_timebase(); }
UINT32 jit_read_tbu(void)                 { return (UINT32)(ppc_read_timebase() >> 32); }

void   jit_write8(UINT32 addr, UINT32 d)  { jit_smc_write(addr); bus_write8(ppc_bus, addr, (UINT8)d); }
void   jit_write16(UINT32 addr, UINT32 d) { jit_smc_write(addr); bus_write16(ppc_bus, addr, (UINT16)d); }
void   jit_write32(UINT32 addr, UINT32 d) { jit_smc_write(addr); bus_write32(ppc_bus, addr, d); }
void   jit_write64(UINT32 addr, UINT64 d) { jit_smc_write(addr); bus_write64(ppc_bus, addr, d); }

/* FP helpers: called with argument in D0, return result in D0 (AAPCS64 FP ABI) */
double jit_fres(double x)    { return (double)(1.0f / (float)x); }
double jit_frsqrte(double x) { return 1.0 / sqrt(x); }
double jit_frsp(double x)    { return (double)(float)x; }

/* The interpreter's FP arithmetic updates FPSCR[FPRF] (result class/sign) via set_fprf().
 * The JIT computes the correct result but omitted this flag; Daytona 2's opponent AI reads
 * it back (mffs/mcrfs) and misbehaves without it. Call after a JIT FP op stores FPR[rD]. */
void jit_set_fprf(UINT32 rD) { set_fprf(FPR(rD)); }

#endif	/* PPC_JIT */
