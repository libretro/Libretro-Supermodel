/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * V60Op3.h
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op3.hxx).
 */

/* TRUSTED */
static UINT32 opINCB(void)
{
   UINT8 appb;
   v60.modadd = PC + 1;
   v60.moddim = 0;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      appb = (UINT8)v60.reg[v60.amout];
   else
      appb = read_byte(&v60.program, v60.amout);

   ADDB(appb, 1, 0);

   if (v60.amflag)
      SETREG8(v60.reg[v60.amout], appb);
   else
      write_byte(&v60.program, v60.amout, appb);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opINCH(void)
{
   UINT16 apph;
   v60.modadd = PC + 1;
   v60.moddim = 1;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      apph = (UINT16)v60.reg[v60.amout];
   else
      apph = read_word_unaligned(&v60.program, v60.amout);

   ADDW(apph, 1, 0);

   if (v60.amflag)
      SETREG16(v60.reg[v60.amout], apph);
   else
      write_word_unaligned(&v60.program, v60.amout, apph);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opINCW(void)
{
   UINT32 appw;
   v60.modadd = PC + 1;
   v60.moddim = 2;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      appw = v60.reg[v60.amout];
   else
      appw = read_dword_unaligned(&v60.program, v60.amout);

   ADDL(appw, 1, 0);

   if (v60.amflag)
      v60.reg[v60.amout] = appw;
   else
      write_dword_unaligned(&v60.program, v60.amout, appw);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opDECB(void)
{
   UINT8 appb;
   v60.modadd = PC + 1;
   v60.moddim = 0;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      appb = (UINT8)v60.reg[v60.amout];
   else
      appb = read_byte(&v60.program, v60.amout);

   SUBB(appb, 1, 0);

   if (v60.amflag)
      SETREG8(v60.reg[v60.amout], appb);
   else
      write_byte(&v60.program, v60.amout, appb);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opDECH(void)
{
   UINT16 apph;
   v60.modadd = PC + 1;
   v60.moddim = 1;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      apph = (UINT16)v60.reg[v60.amout];
   else
      apph = read_word_unaligned(&v60.program, v60.amout);

   SUBW(apph, 1, 0);

   if (v60.amflag)
      SETREG16(v60.reg[v60.amout], apph);
   else
      write_word_unaligned(&v60.program, v60.amout, apph);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opDECW(void)
{
   UINT32 appw;
   v60.modadd = PC + 1;
   v60.moddim = 2;

   v60.amlength1 = ReadAMAddress();

   if (v60.amflag)
      appw = v60.reg[v60.amout];
   else
      appw = read_dword_unaligned(&v60.program, v60.amout);

   SUBL(appw, 1, 0);

   if (v60.amflag)
      v60.reg[v60.amout] = appw;
   else
      write_dword_unaligned(&v60.program, v60.amout, appw);

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opJMP(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 0;

   /* Read the address of the operand */
   ReadAMAddress();

   /* It cannot be a register!! */

   /* Jump there */
   PC = v60.amout;

   return 0;
}

/* TRUSTED */
static UINT32 opJSR(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 0;

   /* Read the address of the operand */
   v60.amlength1 = ReadAMAddress();

   /* It cannot be a register!! */

   /* Save NextPC into the stack */
   SP -= 4;
   write_dword_unaligned(&v60.program, SP, PC + v60.amlength1 + 1);

   /* Jump there */
   PC = v60.amout;

   return 0;
}

/* somewhat TRUSTED */
static UINT32 opPREPARE(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   /* step 1: save frame pointer on the stack */
   SP -= 4;
   write_dword_unaligned(&v60.program, SP, FP);

   /* step 2: FP = new SP */
   FP = SP;

   /* step 3: SP -= operand */
   SP -= v60.amout;

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opRET(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the operand */
   ReadAM();

   /* Read return address from stack */
   PC = read_dword_unaligned(&v60.program, SP);
   SP +=4;

   /* Restore AP from stack */
   AP = read_dword_unaligned(&v60.program, SP);
   SP +=4;

   /* Skip stack frame */
   SP += v60.amout;

   return 0;
}

static UINT32 opTRAP(void)
{
   UINT32 oldPSW;

   v60.modadd = PC + 1;
   v60.moddim = 0;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   /* Normalize the flags */
   NORMALIZEFLAGS();

   switch ((v60.amout >> 4) & 0xF)
   {
   case 0:
      if (!_OV) return v60.amlength1 + 1;
      else break;
   case 1:
      if (_OV) return v60.amlength1 + 1;
      else break;
   case 2:
      if (!_CY) return v60.amlength1 + 1;
      else break;
   case 3:
      if (_CY) return v60.amlength1 + 1;
      else break;
   case 4:
      if (!_Z) return v60.amlength1 + 1;
      else break;
   case 5:
      if (_Z) return v60.amlength1 + 1;
      else break;
   case 6:
      if (!(_CY | _Z)) return v60.amlength1 + 1;
      else break;
   case 7:
      if ((_CY | _Z)) return v60.amlength1 + 1;
      else break;
   case 8:
      if (!_S) return v60.amlength1 + 1;
      else break;
   case 9:
      if (_S) return v60.amlength1 + 1;
      else break;
   case 10:
      break;
   case 11:
      return v60.amlength1 + 1;
   case 12:
      if (!(_S^_OV)) return v60.amlength1 + 1;
      else break;
   case 13:
      if ((_S^_OV)) return v60.amlength1 + 1;
      else break;
   case 14:
      if (!((_S^_OV)|_Z)) return v60.amlength1 + 1;
      else break;
   case 15:
      if (((_S^_OV)|_Z)) return v60.amlength1 + 1;
      else break;
   }

   oldPSW = v60_update_psw_for_exception(0, 0);

   /* Issue the software trap with interrupts */
   SP -= 4;
   write_dword_unaligned(&v60.program, SP, EXCEPTION_CODE_AND_SIZE(0x3000 + 0x100 * (v60.amout & 0xF), 4));

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, oldPSW);

   SP -= 4;
   write_dword_unaligned(&v60.program, SP, PC + v60.amlength1 + 1);

   PC = GETINTVECT(48 + (v60.amout & 0xF));

   return 0;
}

/* TRUSTED */
static UINT32 opRETIU(void)
{
   UINT32 newPSW;
   v60.modadd = PC + 1;
   v60.moddim = 1;

   /* Read the operand */
   ReadAM();

   /* Restore PC and PSW from stack */
   PC = read_dword_unaligned(&v60.program, SP);
   SP += 4;

   newPSW = read_dword_unaligned(&v60.program, SP);
   SP += 4;

   /* Destroy stack frame */
   SP += v60.amout;

   v60WritePSW(newPSW);

   return 0;
}

static UINT32 opRETIS(void)
{
   UINT32 newPSW;

   v60.modadd = PC + 1;
   v60.moddim = 1;

   /* Read the operand */
   ReadAM();

   /* Restore PC and PSW from stack */
   PC = read_dword_unaligned(&v60.program, SP);
   SP += 4;

   newPSW = read_dword_unaligned(&v60.program, SP);
   SP += 4;

   /* Destroy stack frame */
   SP += v60.amout;

   v60WritePSW(newPSW);

   return 0;
}

static UINT32 opSTTASK(void)
{
   int i;
   UINT32 adr;

   v60.modadd = PC + 1;
   v60.moddim = 2;

   v60.amlength1 = ReadAM();

   adr = TR;

   v60WritePSW(v60ReadPSW() | 0x10000000);
   v60SaveStack();

   write_dword_unaligned(&v60.program, adr, TKCW);
   adr += 4;
   if(SYCW & 0x100) {
      write_dword_unaligned(&v60.program, adr, L0SP);
      adr += 4;
   }
   if(SYCW & 0x200) {
      write_dword_unaligned(&v60.program, adr, L1SP);
      adr += 4;
   }
   if(SYCW & 0x400) {
      write_dword_unaligned(&v60.program, adr, L2SP);
      adr += 4;
   }
   if(SYCW & 0x800) {
      write_dword_unaligned(&v60.program, adr, L3SP);
      adr += 4;
   }

   /* 31 registers supported, _not_ 32 */
   for(i = 0; i < 31; i++)
      if(v60.amout & (1 << i)) {
         write_dword_unaligned(&v60.program, adr, v60.reg[i]);
         adr += 4;
      }

   /* #### Ignore the virtual addressing crap. */

   return v60.amlength1 + 1;
}

static UINT32 opGETPSW(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;
   v60.modwritevalw = v60ReadPSW();

   /* Write PSW to the operand */
   v60.amlength1 = WriteAM();

   return v60.amlength1 + 1;
}

static UINT32 opTASI(void)
{
   UINT8 appb;
   v60.modadd = PC + 1;
   v60.moddim = 0;

   /* Load the address of the operand */
   v60.amlength1 = ReadAMAddress();

   /* Load UINT8 from the address */
   if (v60.amflag)
      appb = (UINT8)v60.reg[v60.amout & 0x1f];
   else
      appb = read_byte(&v60.program, v60.amout);

   /* Set the flags for SUB appb, FF */
   SUBB(appb, 0xff, 0);

   /* Write FF in the operand */
   if (v60.amflag)
      SETREG8(v60.reg[v60.amout & 0x1f], 0xff);
   else
      write_byte(&v60.program, v60.amout, 0xff);

   return v60.amlength1 + 1;
}

static UINT32 opCLRTLB(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   /* @@@ TLB not yet emulated */

   return v60.amlength1 + 1;
}

static UINT32 opPOPM(void)
{
   int i;

   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the bit register list */
   v60.amlength1 = ReadAM();
   EXEC_CLOCKS(20 + 5 * count_bits(v60.amout));

   for (i = 0;i < 31;i++)
      if (v60.amout & (1 << i))
      {
         v60.reg[i] = read_dword_unaligned(&v60.program, SP);
         SP += 4;
      }

   if (v60.amout & ((UINT32)1 << 31))
   {
      v60WritePSW((v60ReadPSW() & 0xffff0000) | read_word_unaligned(&v60.program, SP));
      SP += 4;
   }

   return v60.amlength1 + 1;
}

static UINT32 opPUSHM(void)
{
   int i;

   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the bit register list */
   v60.amlength1 = ReadAM();
   EXEC_CLOCKS(14 + 4 * count_bits(v60.amout));

   if (v60.amout & ((UINT32)1 << 31))
   {
      SP -= 4;
      write_dword_unaligned(&v60.program, SP, v60ReadPSW());
   }

   for (i = 0;i < 31;i++)
      if (v60.amout & (1 << (30 - i)))
      {
         SP -= 4;
         write_dword_unaligned(&v60.program, SP, v60.reg[(30 - i)]);
      }

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opTESTB(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 0;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   _Z = (v60.amout == 0);
   _S = ((v60.amout & 0x80) != 0);
   _CY = 0;
   _OV = 0;

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opTESTH(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 1;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   _Z = (v60.amout == 0);
   _S = ((v60.amout & 0x8000) != 0);
   _CY = 0;
   _OV = 0;

   return v60.amlength1 + 1;
}

/* TRUSTED */
static UINT32 opTESTW(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;

   /* Read the operand */
   v60.amlength1 = ReadAM();

   _Z = (v60.amout == 0);
   _S = ((v60.amout & 0x80000000) != 0);
   _CY = 0;
   _OV = 0;

   return v60.amlength1 + 1;
}

static UINT32 opPUSH(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;

   v60.amlength1 = ReadAM();

   SP-=4;
   write_dword_unaligned(&v60.program, SP, v60.amout);

   return v60.amlength1 + 1;
}

static UINT32 opPOP(void)
{
   v60.modadd = PC + 1;
   v60.moddim = 2;
   v60.modwritevalw = read_dword_unaligned(&v60.program, SP);
   SP +=4;
   v60.amlength1 = WriteAM();

   return v60.amlength1 + 1;
}

static UINT32 opINCB_0() { v60.modm = 0; return opINCB(); }
static UINT32 opINCB_1() { v60.modm = 1; return opINCB(); }
static UINT32 opINCH_0() { v60.modm = 0; return opINCH(); }
static UINT32 opINCH_1() { v60.modm = 1; return opINCH(); }
static UINT32 opINCW_0() { v60.modm = 0; return opINCW(); }
static UINT32 opINCW_1() { v60.modm = 1; return opINCW(); }

static UINT32 opDECB_0() { v60.modm = 0; return opDECB(); }
static UINT32 opDECB_1() { v60.modm = 1; return opDECB(); }
static UINT32 opDECH_0() { v60.modm = 0; return opDECH(); }
static UINT32 opDECH_1() { v60.modm = 1; return opDECH(); }
static UINT32 opDECW_0() { v60.modm = 0; return opDECW(); }
static UINT32 opDECW_1() { v60.modm = 1; return opDECW(); }

static UINT32 opJMP_0() { v60.modm = 0; return opJMP(); }
static UINT32 opJMP_1() { v60.modm = 1; return opJMP(); }

static UINT32 opJSR_0() { v60.modm = 0; return opJSR(); }
static UINT32 opJSR_1() { v60.modm = 1; return opJSR(); }

static UINT32 opPREPARE_0() { v60.modm = 0; return opPREPARE(); }
static UINT32 opPREPARE_1() { v60.modm = 1; return opPREPARE(); }

static UINT32 opRET_0() { v60.modm = 0; return opRET(); }
static UINT32 opRET_1() { v60.modm = 1; return opRET(); }

static UINT32 opTRAP_0() { v60.modm = 0; return opTRAP(); }
static UINT32 opTRAP_1() { v60.modm = 1; return opTRAP(); }

static UINT32 opRETIU_0() { v60.modm = 0; return opRETIU(); }
static UINT32 opRETIU_1() { v60.modm = 1; return opRETIU(); }

static UINT32 opRETIS_0() { v60.modm = 0; return opRETIS(); }
static UINT32 opRETIS_1() { v60.modm = 1; return opRETIS(); }

static UINT32 opGETPSW_0() { v60.modm = 0; return opGETPSW(); }
static UINT32 opGETPSW_1() { v60.modm = 1; return opGETPSW(); }

static UINT32 opTASI_0() { v60.modm = 0; return opTASI(); }
static UINT32 opTASI_1() { v60.modm = 1; return opTASI(); }

static UINT32 opCLRTLB_0() { v60.modm = 0; return opCLRTLB(); }
static UINT32 opCLRTLB_1() { v60.modm = 1; return opCLRTLB(); }

static UINT32 opPOPM_0() { v60.modm = 0; return opPOPM(); }
static UINT32 opPOPM_1() { v60.modm = 1; return opPOPM(); }

static UINT32 opPUSHM_0() { v60.modm = 0; return opPUSHM(); }
static UINT32 opPUSHM_1() { v60.modm = 1; return opPUSHM(); }

static UINT32 opTESTB_0() { v60.modm = 0; return opTESTB(); }
static UINT32 opTESTB_1() { v60.modm = 1; return opTESTB(); }

static UINT32 opTESTH_0() { v60.modm = 0; return opTESTH(); }
static UINT32 opTESTH_1() { v60.modm = 1; return opTESTH(); }

static UINT32 opTESTW_0() { v60.modm = 0; return opTESTW(); }
static UINT32 opTESTW_1() { v60.modm = 1; return opTESTW(); }

static UINT32 opPUSH_0() { v60.modm = 0; return opPUSH(); }
static UINT32 opPUSH_1() { v60.modm = 1; return opPUSH(); }

static UINT32 opPOP_0() { v60.modm = 0; return opPOP(); }
static UINT32 opPOP_1() { v60.modm = 1; return opPOP(); }

static UINT32 opSTTASK_0() { v60.modm = 0; return opSTTASK(); }
static UINT32 opSTTASK_1() { v60.modm = 1; return opSTTASK(); }
