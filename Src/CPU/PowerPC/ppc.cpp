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
 * ppc.cpp
 *
 * PowerPC emulator main module. Written by Ville Linde for the original
 * Supermodel project.
 */

/* IBM/Motorola PowerPC 4xx/6xx Emulator */

#include "ppc.h"
#include "ppc_regs.h"

#include <cstring>	// memset()
#include "Supermodel.h"
#include "CPU/Bus.h"

// Typedefs that Supermodel no longer provides
typedef unsigned int	UINT;

// Model 3 context provides read/write handlers
static class IBus	*Bus = NULL;	// pointer to Model 3 bus object (for access handlers)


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


// Stuff added for the 6xx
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
// Sync macros: update both the full XER word and the fast xer_ca byte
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

// PPC_REGS, FPR, FPR32, BATENT, PPC_FETCH_REGION are now in ppc_regs.h



typedef struct {
	int code;
	int subcode;
	void (* handler)(UINT32);
} PPC_OPCODE;



static PPC_REGS ppc;
static UINT32 ppc_rotate_mask[32][32];

static void ppc_change_fetch_region(UINT32 newpc)
{
	UINT32 offset;		//  unsigned wrap around can happen, that's defined behavour 
	UINT32 range;

	for(UINT32 i = 0; ppc.fetch[i].ptr != NULL; i++)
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
	ppc.interrupt_pending |= 0x8;   // mirror for JIT chained-epilogue fast check
}

static inline void ppc_change_pc(UINT32 newpc)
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

static inline UINT8 READ8(UINT32 address)
{
	if (IS_RAM(address, 0))
		return ppc.ram_ptr[address ^ 3];
	return Bus->Read8(address);
}

static inline UINT16 READ16(UINT32 address)
{
	if (IS_RAM(address, 1))
		return *(UINT16 *)&ppc.ram_ptr[address ^ 2];
	return Bus->Read16(address);
}

static inline UINT32 READ32(UINT32 address)
{
	if (IS_RAM(address, 3))
		return *(UINT32 *)&ppc.ram_ptr[address];
	return Bus->Read32(address);
}

static inline UINT64 READ64(UINT32 address)
{
	if (IS_RAM(address, 7))
		return ((UINT64)*(UINT32 *)&ppc.ram_ptr[address] << 32) | *(UINT32 *)&ppc.ram_ptr[address + 4];
	return Bus->Read64(address);
}

#ifdef HAVE_PPC_JIT
// Forward declaration — defined after JitArm64.h is included below.
// Routes interpreter stores through the SMC page-bitmap check so that
// self-modifying code patching (e.g. VF4 patching 0x61CF8 via emit_fallback)
// is detected and the stale JIT block is invalidated.
static void ppc_smc_write(UINT32 addr);
#endif

static inline void WRITE8(UINT32 address, UINT8 data)
{
#ifdef HAVE_PPC_JIT
	ppc_smc_write(address);
#endif
	if (IS_RAM(address, 0))
	{
		ppc.ram_ptr[address ^ 3] = data;
		return;
	}
	Bus->Write8(address,data);
}

static inline void WRITE16(UINT32 address, UINT16 data)
{
#ifdef HAVE_PPC_JIT
	ppc_smc_write(address);
#endif
	if (IS_RAM(address, 1))
	{
		*(UINT16 *)&ppc.ram_ptr[address ^ 2] = data;
		return;
	}
	Bus->Write16(address,data);
}

static inline void WRITE32(UINT32 address, UINT32 data)
{
#ifdef HAVE_PPC_JIT
	ppc_smc_write(address);
#endif
	if (IS_RAM(address, 3))
	{
		*(UINT32 *)&ppc.ram_ptr[address] = data;
		return;
	}
	Bus->Write32(address,data);
}

static inline void WRITE64(UINT32 address, UINT64 data)
{
	if (IS_RAM(address, 7))
	{
		*(UINT32 *)&ppc.ram_ptr[address] = (UINT32)(data >> 32);
		*(UINT32 *)&ppc.ram_ptr[address + 4] = (UINT32)data;
		return;
	}
	Bus->Write64(address,data);
}


/*********************************************************************/


static inline void SET_CR0(INT32 rd)
{
	CR(0) = CR_COMPARE(rd, 0);
}

static inline void SET_CR1(void)
{
	CR(1) = (ppc.fpscr >> 28) & 0xf;
}

static inline void SET_ADD_OV(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( ADD_OV(rd, ra, rb) )
		XER |= XER_SO | XER_OV;
	else
		XER &= ~XER_OV;
}

static inline void SET_SUB_OV(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( SUB_OV(rd, ra, rb) )
		XER |= XER_SO | XER_OV;
	else
		XER &= ~XER_OV;
}

static inline void SET_ADD_CA(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( ADD_CA(rd, ra, rb) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();
}

static inline void SET_SUB_CA(UINT32 rd, UINT32 ra, UINT32 rb)
{
	if( SUB_CA(rd, ra, rb) )
		SET_XER_CA_SET();
	else
		SET_XER_CA_CLR();
}

static inline UINT32 check_condition_code(UINT32 bo, UINT32 bi)
{
	UINT32 bo0 = (bo & 0x10) ? 1 : 0;
	UINT32 bo1 = (bo & 0x08) ? 1 : 0;
	UINT32 bo2 = (bo & 0x04) ? 1 : 0;
	UINT32 bo3 = (bo & 0x02) ? 1 : 0;

	if (bo2 == 0)
		--CTR;

	UINT32 ctr_ok = bo2 | ((CTR != 0) ^ bo3);
	UINT32 condition_ok = bo0 | (CRBIT(bi) ^ (bo1 ^ 0x1));

	return ctr_ok & condition_ok;
}

static inline UINT64 ppc_read_timebase(void)
{
	int cycles = ppc.tb_base_icount - ppc.icount;

	// Timebase is incremented according to timer ratio, so adjust value accordingly
	return ppc.tb + (cycles / ppc.timer_ratio);
}

static inline void ppc_write_timebase_l(UINT32 tbl)
{
	UINT64 tb = ppc_read_timebase();

	ppc.tb_base_icount = ppc.icount + ((ppc.tb_base_icount - ppc.icount) % ppc.timer_ratio);

	ppc.tb = (tb&~0xffffffff)|tbl;
}

static inline void ppc_write_timebase_h(UINT32 tbh)
{
	UINT64 tb = ppc_read_timebase();

	ppc.tb_base_icount = ppc.icount + ((ppc.tb_base_icount - ppc.icount) % ppc.timer_ratio);
	
	ppc.tb = (tb&0xffffffff)|((UINT64)(tbh) << 32);
}

static inline UINT32 read_decrementer(void)
{
	int cycles = ppc.dec_base_icount - ppc.icount;

	// Decrementer is decremented at same rate as timebase, so adjust value accordingly
	return DEC - (cycles / ppc.timer_ratio);
}

static inline void write_decrementer(UINT32 value)
{
	if (((value&0x80000000) && !(read_decrementer()&0x80000000)))
	{
		/* trigger interrupt */
		ppc.interrupt_pending |= 0x2;
		ppc603_check_interrupts();
	}

	ppc.dec_base_icount = ppc.icount + ((ppc.dec_base_icount - ppc.icount) % ppc.timer_ratio);
	
	DEC = value;

	// Check if decrementer exception occurs during execution (exception occurs after decrementer
	// has passed through zero)
	if ((UINT32)(ppc.dec_base_icount / ppc.timer_ratio) > DEC)
		ppc.dec_trigger_cycle = ppc.dec_base_icount - ((1 + DEC) * ppc.timer_ratio);
	else
		ppc.dec_trigger_cycle = 0x7fffffff;
}

/*********************************************************************/

static inline void ppc_set_spr(int spr, UINT32 value)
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
		case SPR603E_TBL_R: // special 603e case
			ppc_write_timebase_l(value);
			return;

		case SPR603E_TBU_R:
		case SPR603E_TBU_W: // special 603e case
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

static inline UINT32 ppc_get_spr(int spr)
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

static inline void ppc_set_msr(UINT32 value)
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

static inline UINT32 ppc_get_msr(void)
{
	return MSR;
}

static inline void ppc_set_cr(UINT32 value)
{
	CR(0) = (value >> 28) & 0xf;
	CR(1) = (value >> 24) & 0xf;
	CR(2) = (value >> 20) & 0xf;
	CR(3) = (value >> 16) & 0xf;
	CR(4) = (value >> 12) & 0xf;
	CR(5) = (value >> 8) & 0xf;
	CR(6) = (value >> 4) & 0xf;
	CR(7) = (value >> 0) & 0xf;
}

static inline UINT32 ppc_get_cr(void)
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

#ifdef HAVE_PPC_JIT
#include "Jit/JitArm64.h"

// Definition of the SMC forward-declared above.
static void ppc_smc_write(UINT32 addr) { JitArm64::get().smc_write(addr); }
#endif

// True while a JIT-compiled block is executing (set/cleared around blk->fn()
// in ppc603.c). Used by ppc_set_irq_line to avoid calling ppc603_check_interrupts()
// mid-block, which would corrupt MSR[EE] and npc before the block returns.
static bool s_jit_executing = false;
static bool s_ppc_jit_enabled = true;

// Cached outside ppc struct so it survives ppc_base_init()'s memset.
static void *s_jit_ram_base = nullptr;

#include "PPCDisasm.h"
#include "ppc603.c"

/********************************************************************/

#include "ppc_ops.c"
#include "ppc_ops.h"

/* Initialization and shutdown */

void ppc_base_init(void)
{
	int i,j;

	memset(&ppc, 0, sizeof(ppc));
	ppc.ram_ptr = (UINT8 *)s_jit_ram_base;   // restore after memset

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
	for( i=0; i < (sizeof(ppc_opcode_common) / sizeof(PPC_OPCODE)); i++ ) {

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

	// tb and dec are incremented every four bus cycles, so calculate default timer ratio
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
		//ErrorLog("PPC: Invalid bus/multiplier combination (bus frequency = %d, multiplier = %1.1f)", config->bus_frequency, multiplier);
	}

	ppc.hid1 = pll_config << 28;
}

void ppc_shutdown(void)
{

}

void ppc_set_irq_line(int irqline)
{
	if (irqline)
	{
		ppc.interrupt_pending |= 0x1 | 0x8;  // 0x8 triggers JIT fast-exit (chained epilogue CBNZ)
		// Guard: ppc603_check_interrupts() modifies MSR[EE] and npc via ppc603_exception().
		// Calling it while a JIT block is mid-execution corrupts those fields before the block
		// returns, leaving EE=0 so jit_done skips IRQ delivery permanently.
		// When s_jit_executing is true the interrupt_pending bits above are sufficient —
		// the chained epilogue's CBNZ exits the chain and jit_done delivers the interrupt safely.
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

UINT64 ppc_total_cycles(void)
{
	return ppc.total_cycles + (UINT64)(ppc.cur_cycles - ppc.icount);
}

int ppc_get_cycles_per_sec()
{
	return ppc.cycles_per_second;
}

int ppc_get_bus_freq_multipler()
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

int ppc_get_timer_ratio()
{
	return ppc.timer_ratio;
}

/******************************************************************************
 Supermodel Interface
******************************************************************************/

void ppc_attach_bus(IBus *BusPtr)
{
	Bus = BusPtr;
}

void ppc_set_ram_ptr(UINT8 *ram_base)	// has to be called before anything is executed
{
	s_jit_ram_base = ram_base;   // survive future ppc_base_init() memsets
	ppc.ram_ptr    = ram_base;
}

void ppc_save_state(blockfile_t *SaveState)
{
	blockfile_new_block(SaveState, "PowerPC", "Src/CPU/PowerPC/ppc.cpp");
	
	// Cycle counting
	blockfile_write(SaveState, &ppc.icount, sizeof(ppc.icount));
	blockfile_write(SaveState, &ppc.cur_cycles, sizeof(ppc.cur_cycles));
	blockfile_write(SaveState, &ppc.total_cycles, sizeof(ppc.total_cycles));
	
	// Registers
	blockfile_write(SaveState, ppc.r, sizeof(ppc.r));
	blockfile_write(SaveState, &ppc.pc, sizeof(ppc.pc));
	blockfile_write(SaveState, &ppc.npc, sizeof(ppc.npc));
	blockfile_write(SaveState, &ppc.lr, sizeof(ppc.lr));
	blockfile_write(SaveState, &ppc.ctr, sizeof(ppc.ctr));
	blockfile_write(SaveState, &ppc.xer, sizeof(ppc.xer));
	blockfile_write(SaveState, &ppc.msr, sizeof(ppc.msr));
	blockfile_write(SaveState, ppc.cr, sizeof(ppc.cr));
	blockfile_write(SaveState, &ppc.pvr, sizeof(ppc.pvr));
	blockfile_write(SaveState, &ppc.srr0, sizeof(ppc.srr0));
	blockfile_write(SaveState, &ppc.srr1, sizeof(ppc.srr1));
	blockfile_write(SaveState, &ppc.srr2, sizeof(ppc.srr2));
	blockfile_write(SaveState, &ppc.srr3, sizeof(ppc.srr3));
	blockfile_write(SaveState, &ppc.hid0, sizeof(ppc.hid0));	
	blockfile_write(SaveState, &ppc.hid1, sizeof(ppc.hid1));
	blockfile_write(SaveState, &ppc.hid2, sizeof(ppc.hid2));
	blockfile_write(SaveState, &ppc.sdr1, sizeof(ppc.sdr1));
	blockfile_write(SaveState, ppc.sprg, sizeof(ppc.sprg));
	blockfile_write(SaveState, &ppc.dsisr, sizeof(ppc.dsisr));
	blockfile_write(SaveState, &ppc.dar, sizeof(ppc.dar));
	blockfile_write(SaveState, &ppc.ear, sizeof(ppc.ear));
	blockfile_write(SaveState, &ppc.dmiss, sizeof(ppc.dmiss));
	blockfile_write(SaveState, &ppc.dcmp, sizeof(ppc.dcmp));
	blockfile_write(SaveState, &ppc.hash1, sizeof(ppc.hash1));
	blockfile_write(SaveState, &ppc.hash2, sizeof(ppc.hash2));
	blockfile_write(SaveState, &ppc.imiss, sizeof(ppc.imiss));
	blockfile_write(SaveState, &ppc.icmp, sizeof(ppc.icmp));
	blockfile_write(SaveState, &ppc.rpa, sizeof(ppc.rpa));
	blockfile_write(SaveState, ppc.ibat, sizeof(ppc.ibat));
	blockfile_write(SaveState, ppc.dbat, sizeof(ppc.dbat));
	
	// These are probably PPC 4xx registers, but who cares, save 'em anyway!
	blockfile_write(SaveState, &ppc.evpr, sizeof(ppc.evpr));
	blockfile_write(SaveState, &ppc.exier, sizeof(ppc.exier));
	blockfile_write(SaveState, &ppc.exisr, sizeof(ppc.exisr));
	blockfile_write(SaveState, &ppc.bear, sizeof(ppc.bear));
	blockfile_write(SaveState, &ppc.besr, sizeof(ppc.besr));
	blockfile_write(SaveState, &ppc.iocr, sizeof(ppc.iocr));
	blockfile_write(SaveState, ppc.br, sizeof(ppc.br));
	blockfile_write(SaveState, &ppc.iabr, sizeof(ppc.iabr));
	blockfile_write(SaveState, &ppc.esr, sizeof(ppc.esr));
	blockfile_write(SaveState, &ppc.iccr, sizeof(ppc.iccr));
	blockfile_write(SaveState, &ppc.dccr, sizeof(ppc.dccr));
	blockfile_write(SaveState, &ppc.pit, sizeof(ppc.pit));
	blockfile_write(SaveState, &ppc.pit_counter, sizeof(ppc.pit_counter));
	blockfile_write(SaveState, &ppc.pit_int_enable, sizeof(ppc.pit_int_enable));
	blockfile_write(SaveState, &ppc.tsr, sizeof(ppc.tsr));
	blockfile_write(SaveState, &ppc.dbsr, sizeof(ppc.dbsr));
	blockfile_write(SaveState, &ppc.sgr, sizeof(ppc.sgr));
	blockfile_write(SaveState, &ppc.pid, sizeof(ppc.pid));
	
	blockfile_write(SaveState, &ppc.reserved, sizeof(ppc.reserved));
	blockfile_write(SaveState, &ppc.reserved_address, sizeof(ppc.reserved_address));
	blockfile_write(SaveState, &ppc.external_int, sizeof(ppc.external_int));
	
	blockfile_write(SaveState, &ppc.tb, sizeof(ppc.tb));
	
	blockfile_write(SaveState, &ppc.dec, sizeof(ppc.dec));
	blockfile_write(SaveState, &ppc.timer_frac, sizeof(ppc.timer_frac));
	blockfile_write(SaveState, &ppc.fpscr, sizeof(ppc.fpscr));
	
	blockfile_write(SaveState, ppc.fpr, sizeof(ppc.fpr));
	blockfile_write(SaveState, ppc.sr, sizeof(ppc.sr));
}

void ppc_load_state(blockfile_t *SaveState)
{	
	if (!blockfile_find_block(SaveState, "PowerPC"))
	{
		ErrorLog("Unable to load PowerPC state. Save state file is corrupt.");
		return;
	}
	
	// Timer and decrementer
	blockfile_read(SaveState, &ppc.icount, sizeof(ppc.icount));
	blockfile_read(SaveState, &ppc.cur_cycles, sizeof(ppc.cur_cycles));
	blockfile_read(SaveState, &ppc.total_cycles, sizeof(ppc.total_cycles));
	
	// Registers
	blockfile_read(SaveState, ppc.r, sizeof(ppc.r));
	blockfile_read(SaveState, &ppc.pc, sizeof(ppc.pc));
	blockfile_read(SaveState, &ppc.npc, sizeof(ppc.npc));
	ppc_change_pc(ppc.npc);
	blockfile_read(SaveState, &ppc.lr, sizeof(ppc.lr));
	blockfile_read(SaveState, &ppc.ctr, sizeof(ppc.ctr));
	blockfile_read(SaveState, &ppc.xer, sizeof(ppc.xer));
	ppc.xer_ca = (ppc.xer >> 29) & 1;
	blockfile_read(SaveState, &ppc.msr, sizeof(ppc.msr));
	blockfile_read(SaveState, ppc.cr, sizeof(ppc.cr));
	blockfile_read(SaveState, &ppc.pvr, sizeof(ppc.pvr));
	blockfile_read(SaveState, &ppc.srr0, sizeof(ppc.srr0));
	blockfile_read(SaveState, &ppc.srr1, sizeof(ppc.srr1));
	blockfile_read(SaveState, &ppc.srr2, sizeof(ppc.srr2));
	blockfile_read(SaveState, &ppc.srr3, sizeof(ppc.srr3));
	blockfile_read(SaveState, &ppc.hid0, sizeof(ppc.hid0));	
	blockfile_read(SaveState, &ppc.hid1, sizeof(ppc.hid1));
	blockfile_read(SaveState, &ppc.hid2, sizeof(ppc.hid2));
	blockfile_read(SaveState, &ppc.sdr1, sizeof(ppc.sdr1));
	blockfile_read(SaveState, ppc.sprg, sizeof(ppc.sprg));
	blockfile_read(SaveState, &ppc.dsisr, sizeof(ppc.dsisr));
	blockfile_read(SaveState, &ppc.dar, sizeof(ppc.dar));
	blockfile_read(SaveState, &ppc.ear, sizeof(ppc.ear));
	blockfile_read(SaveState, &ppc.dmiss, sizeof(ppc.dmiss));
	blockfile_read(SaveState, &ppc.dcmp, sizeof(ppc.dcmp));
	blockfile_read(SaveState, &ppc.hash1, sizeof(ppc.hash1));
	blockfile_read(SaveState, &ppc.hash2, sizeof(ppc.hash2));
	blockfile_read(SaveState, &ppc.imiss, sizeof(ppc.imiss));
	blockfile_read(SaveState, &ppc.icmp, sizeof(ppc.icmp));
	blockfile_read(SaveState, &ppc.rpa, sizeof(ppc.rpa));
	blockfile_read(SaveState, ppc.ibat, sizeof(ppc.ibat));
	blockfile_read(SaveState, ppc.dbat, sizeof(ppc.dbat));
	
	blockfile_read(SaveState, &ppc.evpr, sizeof(ppc.evpr));
	blockfile_read(SaveState, &ppc.exier, sizeof(ppc.exier));
	blockfile_read(SaveState, &ppc.exisr, sizeof(ppc.exisr));
	blockfile_read(SaveState, &ppc.bear, sizeof(ppc.bear));
	blockfile_read(SaveState, &ppc.besr, sizeof(ppc.besr));
	blockfile_read(SaveState, &ppc.iocr, sizeof(ppc.iocr));
	blockfile_read(SaveState, ppc.br, sizeof(ppc.br));
	blockfile_read(SaveState, &ppc.iabr, sizeof(ppc.iabr));
	blockfile_read(SaveState, &ppc.esr, sizeof(ppc.esr));
	blockfile_read(SaveState, &ppc.iccr, sizeof(ppc.iccr));
	blockfile_read(SaveState, &ppc.dccr, sizeof(ppc.dccr));
	blockfile_read(SaveState, &ppc.pit, sizeof(ppc.pit));
	blockfile_read(SaveState, &ppc.pit_counter, sizeof(ppc.pit_counter));
	blockfile_read(SaveState, &ppc.pit_int_enable, sizeof(ppc.pit_int_enable));
	blockfile_read(SaveState, &ppc.tsr, sizeof(ppc.tsr));
	blockfile_read(SaveState, &ppc.dbsr, sizeof(ppc.dbsr));
	blockfile_read(SaveState, &ppc.sgr, sizeof(ppc.sgr));
	blockfile_read(SaveState, &ppc.pid, sizeof(ppc.pid));
	
	blockfile_read(SaveState, &ppc.reserved, sizeof(ppc.reserved));
	blockfile_read(SaveState, &ppc.reserved_address, sizeof(ppc.reserved_address));
	blockfile_read(SaveState, &ppc.external_int, sizeof(ppc.external_int));
	
	blockfile_read(SaveState, &ppc.tb, sizeof(ppc.tb));
	
	blockfile_read(SaveState, &ppc.dec, sizeof(ppc.dec));
	blockfile_read(SaveState, &ppc.timer_frac, sizeof(ppc.timer_frac));
	blockfile_read(SaveState, &ppc.fpscr, sizeof(ppc.fpscr));
	
	blockfile_read(SaveState, ppc.fpr, sizeof(ppc.fpr));
	blockfile_read(SaveState, ppc.sr, sizeof(ppc.sr));
}

UINT32 ppc_get_gpr(unsigned num)
{
	return ppc.r[num&31];
}

double ppc_get_fpr(unsigned num)
{
	return ppc.fpr[num&31].fd;
}

UINT32 ppc_get_lr(void)
{
	return ppc.lr;
}
	
UINT32 ppc_read_spr(unsigned spr)
{
	return ppc_get_spr(spr);
}

UINT32 ppc_read_sr(unsigned num)
{
	return ppc.sr[num&15];
}

/******************************************************************************
 Debugger Interface
******************************************************************************/

void ppc_break()
{	
	//
}

void ppc_set_pc(UINT32 pc)
{
	ppc.pc = pc;
	ppc_change_pc(pc);
	ppc.npc = pc + 4;
}

UINT8 ppc_get_cr(unsigned num)
{
	return ppc.cr[num&7];
}

void ppc_set_cr(unsigned num, UINT8 val)
{
	ppc.cr[num&7] = val;
}

void ppc_set_gpr(unsigned num, UINT32 val)
{
	ppc.r[num&31] = val;
}

void ppc_set_fpr(unsigned num, double val)
{
	ppc.fpr[num&31].fd = val;
}

void ppc_write_spr(unsigned spr, UINT32 val)
{
	ppc_set_spr(spr, val);
}

void ppc_write_sr(unsigned num, UINT32 val)
{
	ppc.sr[num&15] = val;
}

UINT32 ppc_read_msr()
{
	return ppc_get_msr();
}

// ---------------------------------------------------------------------------
// JIT support functions (aarch64 only) — extern "C" so JitArm64.o can link
// ---------------------------------------------------------------------------

extern "C" {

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
	if (offset <= range)
		return ppc.cur_fetch.ptr[offset / 4];
	for (int i = 0; ppc.fetch[i].ptr != NULL; i++) {
		offset = pc - ppc.fetch[i].start;
		range  = ppc.fetch[i].end - ppc.fetch[i].start;
		if (offset <= range)
			return ppc.fetch[i].ptr[offset / 4];
	}
	return 0;
}

void ppc_check_interrupts_jit(void)
{
	ppc603_check_interrupts();
}

// Memory bridge functions: called directly by JIT-compiled blocks
UINT32 jit_read8(UINT32 addr)             { return (UINT32)Bus->Read8(addr); }
UINT32 jit_read16(UINT32 addr)            { return (UINT32)Bus->Read16(addr); }
UINT32 jit_read32(UINT32 addr)            { return Bus->Read32(addr); }
UINT64 jit_read64(UINT32 addr)            { return Bus->Read64(addr); }
UINT32 jit_read_tbl(void)                 { return (UINT32)ppc_read_timebase(); }
UINT32 jit_read_tbu(void)                 { return (UINT32)(ppc_read_timebase() >> 32); }

// SMC helper: invalidate any JIT block whose PC range covers addr.
#ifdef HAVE_PPC_JIT
static inline void smc_check(UINT32 addr) { JitArm64::get().smc_write(addr); }
#else
static inline void smc_check(UINT32 addr) { (void)addr; }
#endif

void   jit_write8(UINT32 addr, UINT32 d)  { smc_check(addr); Bus->Write8(addr, (UINT8)d); }
void   jit_write16(UINT32 addr, UINT32 d) { smc_check(addr); Bus->Write16(addr, (UINT16)d); }
void   jit_write32(UINT32 addr, UINT32 d) { smc_check(addr); Bus->Write32(addr, d); }
void   jit_write64(UINT32 addr, UINT64 d) { Bus->Write64(addr, d); }


// FP helpers: called with argument in D0, return result in D0 (AAPCS64 FP ABI)
double jit_fres(double x)    { return (double)(1.0f / (float)x); }
double jit_frsqrte(double x) { return 1.0 / sqrt(x); }
double jit_frsp(double x)    { return (double)(float)x; }

// The interpreter's FP arithmetic updates FPSCR[FPRF] (result class/sign) via set_fprf().
// The JIT computes the correct result but omitted this flag; Daytona 2's opponent AI reads
// it back (mffs/mcrfs) and misbehaves without it. Call after a JIT FP op stores FPR[rD].
void jit_set_fprf(UINT32 rD) { set_fprf(FPR(rD)); }

} // extern "C"
