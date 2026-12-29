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
 * V60Op5.h
 *
 *  HALT: must add log
 *
 * Based on original work by Farfetch'd and R. Belmont in MAME. Portions
 * Copyright (c) Farfetch'd and R. Belmont, used under the BSD 3-Clause
 * License: see Docs/README.txt.
 *
 * From Supermodel, ported to it from MAME (src/devices/cpu/v60/op5.hxx).
 */

static UINT32 opBRK(void)
{
/*
    UINT32 oldPSW = v60_update_psw_for_exception(0, 0);

    SP -=4;
    write_dword_unaligned(&v60.program, SP, EXCEPTION_CODE_AND_SIZE(0x0d00, 4));
    SP -=4;
    write_dword_unaligned(&v60.program, SP, oldPSW);
    SP -=4;
    write_dword_unaligned(&v60.program, SP, PC + 1);
    PC = GETINTVECT(13);
*/

   return 1;
}

static UINT32 opBRKV(void)
{
   UINT32 oldPSW = v60_update_psw_for_exception(0, 0);

   SP -=4;
   write_dword_unaligned(&v60.program, SP, PC);
   SP -=4;
   write_dword_unaligned(&v60.program, SP, EXCEPTION_CODE_AND_SIZE(0x1501, 4));
   SP -=4;
   write_dword_unaligned(&v60.program, SP, oldPSW);
   SP -=4;
   write_dword_unaligned(&v60.program, SP, PC + 1);
   PC = GETINTVECT(21);

   return 0;
}

static UINT32 opCLRTLBA(void)
{
   /* @@@ TLB not yet supported */
   return 1;
}

static UINT32 opDISPOSE(void)
{
   SP = FP;
   FP = read_dword_unaligned(&v60.program, SP);
   SP +=4;

   return 1;
}

static UINT32 opHALT(void)
{
   /* It should wait for an interrupt */
   return 1;
}

/* TRUSTED */
static UINT32 opNOP(void)
{
   return 1;
}

static UINT32 opRSR(void)
{
   PC = read_dword_unaligned(&v60.program, SP);
   SP +=4;

   return 0;
}

static UINT32 opTRAPFL(void)
{
   if ((TKCW & 0x1F0) & ((v60ReadPSW() & 0x1F00) >> 4))
   {
      /* @@@ FPU exception */
      fatalerror("Hit TRAPFL! PC=%x\n", PC);
      return 0;
   }

   return 1;
}
