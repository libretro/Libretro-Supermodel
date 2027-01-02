/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2021 Bart Trzynadlowski, Nik Henson, Ian Curtis,
 **                     Harry Tuttle, and Spindizzi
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
 * Model3.c
 *
 * A complete Model 3 machine.
 *
 * To-Do List
 * ----------
 *  - Save state format has changed slightly. No longer need dmaUnknownRegister
 *    in Real3D.cpp and security board-related variable was added to Model 3
 *    state. PowerPC timing variables have changed. Before 0.3a release,
 *    important to change format version #.
 *  - Remove SWAP32() macros and have little endian devices flip data
 *    around themselves. Bus standard should be big endian.
 *  - ROM sets should probably be handled with a class that manages ROM
 *    loading, the game list, as well as ROM patching
 *  - Wrap up CPU emulation inside a class.
 *  - Update the to-do list! I forgot lots of other stuff here :)
 *
 * PowerPC Address Map (may be slightly out of date/incomplete)
 * -------------------
 * 00000000-007FFFFF  RAM
 * 84000000-8400003F  Real3D Status Registers
 * 88000000-88000007  Real3D Command Port
 * 8C000000-8C3FFFFF  Real3D Culling RAM (Low)
 * 8E000000-8E0FFFFF  Real3D Culling RAM (High)
 * 90000000-9000000B  Real3D VROM Texture Port
 * 94000000-940FFFFF  Real3D Texture FIFO
 * 98000000-980FFFFF  Real3D Polygon RAM
 * C0000000-C000FFFF  Netboard Shared RAM (Step 1.5+)
 * C0010000-C00101FF  Netboard Registers (Step 1.5+)
 * C0020000-C002FFFF  Netboard Program RAM (Step 1.5+)
 * C0000000-C00000FF  SCSI (Step 1.x)
 * C1000000-C10000FF  SCSI (Step 1.x) (Lost World expects it here)
 * C2000000-C20000FF  Real3D DMA (Step 2.x)
 * F0040000-F004003F  Input (Controls) Registers
 * F0080000-F0080007  Sound Board Registers
 * F00C0000-F00DFFFF  Backup RAM
 * F0100000-F010003F  System Registers
 * F0140000-F014003F  Real-Time Clock
 * F0180000-F019FFFF  Security Board RAM
 * F01A0000-F01A003F  Security Board Registers
 * F0800CF8-F0800CFF  MPC105 CONFIG_ADDR (Step 1.x)
 * F0C00CF8-F0800CFF  MPC105 CONFIG_DATA (Step 1.x)
 * F1000000-F10F7FFF  Tile Generator Pattern Table
 * F10F8000-F10FFFFF  Tile Generator Name Table
 * F1100000-F111FFFF  Tile Generator Palette
 * F1180000-F11800FF  Tile Generator Registers
 * F8FFF000-F8FFF0FF  MPC105 (Step 1.x) or MPC106 (Step 2.x) Registers
 * F9000000-F90000FF  NCR 53C810 Registers (Step 1.x?)
 * FEC00000-FEDFFFFF  MPC106 CONFIG_ADDR (Step 2.x)
 * FEE00000-FEFFFFFF  MPC106 CONFIG_DATA (Step 2.x)
 * FF000000-FF7FFFFF  Banked CROM (CROMxx)
 * FF800000-FFFFFFFF  Fixed CROM
 *
 * Endianness
 * ----------
 * We assume a little endian machine and so for speed, PowerPC RAM and ROM
 * regions are byte reversed, which means that aligned words can be read and
 * written without any conversion. Problems arise when the PowerPC accesses
 * little endian devices, like the tile generator, MPC10x, or Real3D. Then, the
 * access must be carried out carefully one byte at a time or by manually byte
 * reversing first (because the PowerPC will already have byte reversed it).
 *
 * System Registers
 * ----------------
 *
 * F0100014: IRQ Enable
 *   7   6   5   4   3   2   1   0
 * +---+---+---+---+---+---+---+---+
 * | ? |SND| ? |NET|VGP|VDP|VBL|VD0|
 * +---+---+---+---+---+---+---+---+
 *    SND   SCSP (sound)
 *    NET   Network
 *    VGP   GP done (geometry processing)
 *    VDP   DP done (display processing)
 *    VBL   VBlank start
 *    VD0   Unknown video-related
 *    0 = Disable, 1 = Enable
 *
 * Game Buttons
 * ------------
 *
 * For further information, see read_inputs().
 *
 * Offset 0x04, bank 0:
 *
 *    7   6   5   4   3   2   1   0
 *  +---+---+---+---+---+---+---+---+
 *  | ? | ? |ST2|ST1|SVA|TSA|CN2|CN1|
 *  +---+---+---+---+---+---+---+---+
 *    CNx   Coin 1, Coin 2
 *    TSA   Test Button A
 *    SVA   Service Button A
 *    STx   Start 1, Start 2
 *
 * Offset 0x04, bank 1:
 *
 *    7   6   5   4   3   2   1   0
 *  +---+---+---+---+---+---+---+---+
 *  |TSB|SVB|EEP| ? | ? | ? | ? | ? |
 *  +---+---+---+---+---+---+---+---+
 *    EEP   Mapped to EEPROM (values written here are ignored)
 *    SVB   Service Button B
 *    TSB   Test Button B
 *
 * Offset 0x08:
 *
 *    7   6   5   4   3   2   1   0
 *  +---+---+---+---+---+---+---+---+
 *  |G27|G26|G25|G24|G23|G22|G21|G20|
 *  +---+---+---+---+---+---+---+---+
 *    G2x   Game-specific
 *
 * Offset 0x0C:
 *
 *    7   6   5   4   3   2   1   0
 *  +---+---+---+---+---+---+---+---+
 *  |G37|G36|G35|G34|G33|G32|G31|G30|
 *  +---+---+---+---+---+---+---+---+
 *    G3x   Game-specific
 *
 * Game-specific buttons:
 *
 *  Scud Race:
 *    G27   ---
 *    G26   Shift 2 when combined w/ G25, Shift 1 when combined w/ G24
 *    G25   Shift 4
 *    G24   Shift 3
 *    G23   VR4 Green
 *    G22   VR3 Yellow
 *    G21   VR2 Blue
 *    G20   VR1 Red
 *
 *  Virtua Fighter 3, Fighting Vipers 2:
 *    G27   Right
 *    G26   Left
 *    G25   Down
 *    G24   Up
 *    G23   Punch
 *    G22   Kick
 *    G21   Guard
 *    G20   Escape (VF3 only)
 *
 *  Sega Rally 2:
 *    G21   Hand Brake
 *    G20   View Change
 *
 *  Lost World, LA Machineguns:
 *    G20   Gun trigger
 *
 *  Star Wars Trilogy:
 *    G20   Event button
 *    G25   Trigger
 *
 *  Virtual On 2:
 *    G27   Left Lever Left
 *    G26   Left Lever Right
 *    G25   Left Lever Up
 *    G24   Left Lever Down
 *    G23   ---
 *    G22   ---
 *    G21   Left Turbo
 *    G20   Left Shot Trigger
 *    G37   Right Lever Left
 *    G36   Right Lever Right
 *    G35   Right Lever Up
 *    G34   Right Lever Down
 *    G33   ---
 *    G32   ---
 *    G31   Right Turbo
 *    G30   Right Shot Trigger
 *
 * Misc. Notes
 * -----------
 *
 * daytona2:
 *  - Base address of program in CROM: 0x600000
 *  - 0x10019E is the location in RAM which contains link type.
 *  - Region menu can be accessed by entering test mode, holding start, and
 *    pressing: green, green, blue, yellow, red, yellow, blue
 *   (VR4,4,2,3,1,3,2).
 *
 * magtruck:
 *    Found a way to unlock region in Magical truck
 *    If Midi data port returns 0, magtruck is locked to japan region
 *    if Midi data port returns 1, magtruck region can be changed to export, usa, australian
 *    We decided to make a rom patch instead of introducing a specific config to allow the region to be set
 *    Reminder : to change region in magtruck, use the region menu code
 *               enter Service menu with Test, then Start P1, Start P1, Service, Start P1, Service, Test (default keys : 6 then 1 1 5 1 5 6)
 *    note : rom patch is active by default, comment the patch in games.xml if you want Japan region
 *
 */

#include <stdlib.h>
#include <string.h>

#include <encodings/crc32.h>
#include <features/features_cpu.h>
#include <formats/rbmp.h>
#include <retro_endianness.h>
#include <streams/file_stream.h>

#include "Model3/Model3.h"
#include "OSD/Logger.h"
#include "OSD/Video.h"
#include "OSD/libretro/CoreOptionsTypes.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"
#include "Util/ByteSwap.h"

#define MB                0x100000

/* The memories of the machine, all in one allocation */
#define RAM_SIZE          (8 * MB)
#define CROM_SIZE         (8 * MB)
#define BANKED_CROM_SIZE  (128 * MB)
#define VROM_SIZE         (64 * MB)
#define BACKUP_RAM_SIZE   0x20000
#define SECURITY_RAM_SIZE 0x20000
#define SOUND_ROM_SIZE    0x80000
#define SAMPLE_ROM_SIZE   (16 * MB)
#define DSB_ROM_SIZE      0x20000
#define MPEG_ROM_SIZE     DSB_MPEG_ROM_SIZE
#define DRIVE_ROM_SIZE    0x10000
#define NET_BUFFER_SIZE   0x20000
#define NET_RAM_SIZE      0x10000

#define MEMORY_SIZE       (RAM_SIZE + CROM_SIZE + BANKED_CROM_SIZE + VROM_SIZE \
                           + BACKUP_RAM_SIZE + SECURITY_RAM_SIZE + SOUND_ROM_SIZE \
                           + SAMPLE_ROM_SIZE + DSB_ROM_SIZE + MPEG_ROM_SIZE \
                           + DRIVE_ROM_SIZE + NET_BUFFER_SIZE + NET_RAM_SIZE)

/* The displayed lines of a frame, and all of them. The timing is taken to be that
 * of the System 24: 25 lines of top border, 384 of picture, 11 of bottom border and
 * 4 of vertical sync, 57.524160 times a second. */
#define DISPLAY_LINES     384
#define FRAME_LINES       424
#define FRAME_RATE        57.524160f

/******************************************************************************
 Model 3 Inputs

 Game controls. The EEPROM is mapped here as well.
******************************************************************************/

static UINT8 read_inputs(model3_t *m, unsigned reg)
{
   const inputs_t *in   = m->inputs;
   const uint32_t games = m->game.inputs;
   UINT8 adc[8];
   UINT8 data;
   reg &= 0x3F;
   switch (reg)
   {
   case 0x00:  /* input bank */
      return m->input_bank;

   case 0x04:  /* current input bank */

      data = 0xFF;

      if ((m->input_bank&1) == 0)
      {
         data &= ~(in->coin[0].value);        /* Coin 1 */
         data &= ~(in->coin[1].value<<1);     /* Coin 2 */
         data &= ~(in->test[0].value<<2);     /* Test A */
         data &= ~(in->service[0].value<<3);  /* Service A */
         data &= ~(in->start[0].value<<4);    /* Start 1 */
         data &= ~(in->start[1].value<<5);    /* Start 2 */
      }
      else
      {
         data &= ~(in->service[1].value<<6);  /* Service B */
         data &= ~(in->test[1].value<<7);     /* Test B */
         data = (data&0xDF)|(eeprom_read(&m->eeprom)<<5);    /* bank 1 contains EEPROM data bit */
      }

      if (games & GAME_INPUT_SKI)
      {
         if ((m->input_bank&1) == 0)
         {
            data &= ~(in->ski_poll_left.value<<5);
            data &= ~(in->ski_select1.value<<6);
            data &= ~(in->ski_select2.value<<7);
            data &= ~(in->ski_select3.value<<4);
         }
      }

      return data;

   case 0x08:  /* game-specific inputs */

      data = 0xFF;

      if (games & GAME_INPUT_SKI)
      {
         data &= ~(in->ski_poll_right.value<<0);
      }

      if (games & GAME_INPUT_JOYSTICK1)
      {
         data &= ~(in->up[0].value<<5);     /* P1 Up */
         data &= ~(in->down[0].value<<4);   /* P1 Down */
         data &= ~(in->left[0].value<<7);   /* P1 Left */
         data &= ~(in->right[0].value<<6);  /* P1 Right */
      }

      if (games & GAME_INPUT_FIGHTING)
      {
         data &= ~(in->escape[0].value<<3); /* P1 Escape */
         data &= ~(in->guard[0].value<<2);  /* P1 Guard */
         data &= ~(in->kick[0].value<<1);   /* P1 Kick */
         data &= ~(in->punch[0].value<<0);  /* P1 Punch */
      }

      if (games & GAME_INPUT_SPIKEOUT)
      {
         data &= ~(in->shift.value<<2);     /* Shift */
         data &= ~(in->beat.value<<0);      /* Beat */
         data &= ~(in->charge.value<<1);    /* Charge */
         data &= ~(in->jump.value<<3);      /* Jump */
      }

      if (games & GAME_INPUT_SOCCER)
      {
         data &= ~(in->short_pass[0].value<<2);  /* P1 Short Pass */
         data &= ~(in->long_pass[0].value<<0);   /* P1 Long Pass */
         data &= ~(in->shoot[0].value<<1);      /* P1 Shoot */
      }

      if (games & GAME_INPUT_VR4)
      {
         data &= ~(in->vr[0].value<<0); /* VR1 Red */
         data &= ~(in->vr[1].value<<1); /* VR2 Blue */
         data &= ~(in->vr[2].value<<2); /* VR3 Yellow */
         data &= ~(in->vr[3].value<<3); /* VR4 Green */
      }

      if (games & GAME_INPUT_VIEWCHANGE)
      {
         /* Harley is wired slightly differently */
         if (games & GAME_INPUT_HARLEY)
            data &= ~(in->view_change.value<<1);  /* View change */
         else
            data &= ~(in->view_change.value<<0);  /* View change */
      }

      if (games & GAME_INPUT_SHIFT4)
      {
         if (in->gear_shift4.value == 2)       /* Shift 2 */
            data &= ~0x60;
         else if (in->gear_shift4.value == 4)  /* Shift 4 */
            data &= ~0x20;
         if (in->gear_shift4.value == 1)       /* Shift 1 */
            data &= ~0x50;
         else if (in->gear_shift4.value == 3)  /* Shift 3 */
            data &= ~0x10;
      }

      if (games & GAME_INPUT_SHIFTUPDOWN)
      {
         /* Harley is wired slightly differently */
         if (games & GAME_INPUT_HARLEY)
         {
            if (in->gear_shift_up.value)         /* Shift up */
               data &= ~0x20;
            else if (in->gear_shift_down.value)  /* Shift down */
               data &= ~0x10;
         }
         else
         {
            if (in->gear_shift_up.value)         /* Shift up */
               data &= ~0x50;
            else if (in->gear_shift_down.value)  /* Shift down */
               data &= ~0x60;
         }
      }

      if (games & GAME_INPUT_HANDBRAKE)
         data &= ~(in->hand_brake.value<<1);   /* Hand brake */

      if (games & GAME_INPUT_HARLEY)
         data &= ~(in->music_select.value<<0); /* Music select */

      if (games & GAME_INPUT_GUN1)
         data &= ~(in->trigger[0].value<<0);  /* P1 Trigger */

      if (games & GAME_INPUT_ANALOG_JOYSTICK)
      {
         data &= ~(in->analog_joy_trigger1.value<<5); /* Trigger 1 */
         data &= ~(in->analog_joy_trigger2.value<<4); /* Trigger 2 */
         data &= ~(in->analog_joy_event1.value<<0);   /* Event Button 1 */
         data &= ~(in->analog_joy_event2.value<<1);   /* Event Button 2 */
      }

      if (games & GAME_INPUT_TWIN_JOYSTICKS) /* First twin joystick */
      {
         /*
          * Process left joystick inputs first
          */

         /* Shot trigger and Turbo */
         data &= ~(in->twin_joy_shot1.value<<0);
         data &= ~(in->twin_joy_turbo1.value<<1);

         /* Stick */
         data &= ~(in->twin_joy_left1.value<<7);
         data &= ~(in->twin_joy_right1.value<<6);
         data &= ~(in->twin_joy_up1.value<<5);
         data &= ~(in->twin_joy_down1.value<<4);

         /*
          * Next, process twin joystick macro inputs (higher level inputs
          * that map to actions on both joysticks simultaneously).
          */

         /*
          * Forward/reverse/turn are mutually exclusive.
          *
          * Turn Left:   1D 2U
          * Turn Right:  1U 2D
          * Forward:     1U 2U
          * Reverse:     1D 2D
          */
         if (in->twin_joy_turn_left.value)
            data &= ~0x10;
         else if (in->twin_joy_turn_right.value)
            data &= ~0x20;
         else if (in->twin_joy_forward.value)
            data &= ~0x20;
         else if (in->twin_joy_reverse.value)
            data &= ~0x10;

         /*
          * Strafe/crouch/jump are mutually exclusive.
          *
          * Strafe Left:   1L 2L
          * Strafe Right:  1R 2R
          * Jump:          1L 2R
          * Crouch:        1R 2L
          */
         if (in->twin_joy_strafe_left.value)
            data &= ~0x80;
         else if (in->twin_joy_strafe_right.value)
            data &= ~0x40;
         else if (in->twin_joy_jump.value)
            data &= ~0x80;
         else if (in->twin_joy_crouch.value)
            data &= ~0x40;
      }

      if (games & GAME_INPUT_ANALOG_GUN1)
      {
         data &= ~(in->analog_trigger_left[0].value<<0);
         data &= ~(in->analog_trigger_right[0].value<<1);
      }

      if (games & GAME_INPUT_MAGTRUCK)
         data &= ~(in->magical_pedal1.value << 0);

      if (games & GAME_INPUT_FISHING)
      {
         if (m->fishing_upright)
         {
            /* bass fishing */
            data &= ~(in->fishing_cast.value << 0);
            data &= ~(in->fishing_select.value << 1);
         }
         else
         {
            /* get bass fishing */
            data &= ~(!in->fishing_cast.value << 4);
            data &= ~(!in->fishing_select.value << 5);
         }
      }
      return data;

   case 0x10: /* Drive board */
         return m->output_register[0];
   case 0x14: /* Lamps */
         return m->output_register[1];

   case 0x0C:  /* game-specific inputs */

      data = 0xFF;

      if (drive_board_attached(&m->drive_board) && m->drive_board.type != DRIVE_BOARD_TYPE_BILLBOARD)
      {
         /* If driveboard is set as billboard, don't read BillBoard reg (no inputs) */
         data = drive_board_read(&m->drive_board);
      }

      if (games & GAME_INPUT_JOYSTICK2)
      {
         data &= ~(in->up[1].value<<5);     /* P2 Up */
         data &= ~(in->down[1].value<<4);   /* P2 Down */
         data &= ~(in->left[1].value<<7);   /* P2 Left */
         data &= ~(in->right[1].value<<6);  /* P2 Right */
      }

      if (games & GAME_INPUT_FIGHTING)
      {
         data &= ~(in->escape[1].value<<3); /* P2 Escape */
         data &= ~(in->guard[1].value<<2);  /* P2 Guard */
         data &= ~(in->kick[1].value<<1);   /* P2 Kick */
         data &= ~(in->punch[1].value<<0);  /* P2 Punch */
      }

      if (games & GAME_INPUT_SOCCER)
      {
         data &= ~(in->short_pass[1].value<<2);  /* P2 Short Pass */
         data &= ~(in->long_pass[1].value<<0);   /* P2 Long Pass */
         data &= ~(in->shoot[1].value<<1);      /* P2 Shoot */
      }

      if (games & GAME_INPUT_TWIN_JOYSTICKS) /* Second twin joystick (see register 0x08 for comments) */
      {

         data &= ~(in->twin_joy_shot2.value<<0);
         data &= ~(in->twin_joy_turbo2.value<<1);

         data &= ~(in->twin_joy_left2.value<<7);
         data &= ~(in->twin_joy_right2.value<<6);
         data &= ~(in->twin_joy_up2.value<<5);
         data &= ~(in->twin_joy_down2.value<<4);

         if (in->twin_joy_turn_left.value)
            data &= ~0x20;
         else if (in->twin_joy_turn_right.value)
            data &= ~0x10;
         else if (in->twin_joy_forward.value)
            data &= ~0x20;
         else if (in->twin_joy_reverse.value)
            data &= ~0x10;

         if (in->twin_joy_strafe_left.value)
            data &= ~0x80;
         else if (in->twin_joy_strafe_right.value)
            data &= ~0x40;
         else if (in->twin_joy_jump.value)
            data &= ~0x40;
         else if (in->twin_joy_crouch.value)
            data &= ~0x80;
      }

      if (games & GAME_INPUT_GUN2)
         data &= ~(in->trigger[1].value<<0);  /* P2 Trigger */

      if (games & GAME_INPUT_ANALOG_GUN2)
      {
         data &= ~(in->analog_trigger_left[1].value<<0);
         data &= ~(in->analog_trigger_right[1].value<<1);
      }

      if (games & GAME_INPUT_MAGTRUCK)
         data &= ~(in->magical_pedal2.value << 0);

      return data;

   case 0x18:         /* swtrilgy and getbass. Remove IO board error on getbass. Not sure, but may be related to device feedback ? */
         data = 0x7f;   /* Note : when this returned value is wrong, there is a side effect on Ocean Hunter game, a sort of 3d interlaced effect */
         if (m->fishing_deluxe)  /* Prevent I/O erreur after a while (related to tension) */
         {
               data = 0x01;
         }
         return data;

   case 0x2C:  /* Serial FIFO 1 */
      return m->serial_fifo1;

   case 0x30:  /* Serial FIFO 2 */
      return m->serial_fifo2;

   case 0x34:  /* Serial FIFO full/empty flags */
      if (games & (GAME_INPUT_GUN1 | GAME_INPUT_GUN2)) {
         return 0x0C;
      }
      else {
         return 0;
      }

   case 0x3C:  /* ADC */

      /* Load ADC channels with input data */
      memset(adc, 0, sizeof(adc));
      if (games & GAME_INPUT_VEHICLE)
      {
         adc[0] = (UINT8)in->steering.value;
         adc[1] = (UINT8)in->accelerator.value;
         adc[2] = (UINT8)in->brake.value;
         if (games & GAME_INPUT_HARLEY)
            adc[3] = (UINT8)in->rear_brake.value;
      }

      if (games & GAME_INPUT_ANALOG_JOYSTICK)
      {
         adc[0] = (UINT8)in->analog_joy_y.value;
         adc[1] = (UINT8)in->analog_joy_x.value;
      }

      if (games & (GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2))
      {
         adc[0] = (UINT8)in->analog_gun_x[0].value;
         adc[2] = (UINT8)in->analog_gun_y[0].value;
         adc[1] = (UINT8)in->analog_gun_x[1].value;
         adc[3] = (UINT8)in->analog_gun_y[1].value;

         /*
          * Unclear why this is necessary or how to cleanly fix it, so I'm
          * disabling it but leaving it here for future reference. The proper fix is
          * probably to allow users to define inverted controls for this game only,
          * which means the input system must support loading per-game config (not
          * all analog_gun games require axis inversion to be playable).
          */
         if (m->guns_paired)
         {
            adc[0] =       (UINT8)in->analog_gun_x[0].value; /* order is different for some reason in lost world */
            adc[1] = 255 - (UINT8)in->analog_gun_y[0].value; /* why are values inverted? is this the wrong place to fix this */
            adc[2] =       (UINT8)in->analog_gun_x[1].value;
            adc[3] = 255 - (UINT8)in->analog_gun_y[1].value;
         }
      }

      if (games & GAME_INPUT_SKI)
      {
         adc[0] = (UINT8)in->ski_y.value;
         adc[1] = (UINT8)in->ski_x.value;
      }

      if (games & GAME_INPUT_MAGTRUCK)
      {
         adc[0] = (UINT8)(in->magical_lever1.value);
         adc[1] = (UINT8)(in->magical_lever2.value);
      }

      if (games & GAME_INPUT_FISHING)
      {
         adc[0] = (UINT8)(in->fishing_rod_y.value);
         adc[1] = (UINT8)(in->fishing_rod_x.value);
         adc[2] = (UINT8)(in->fishing_tension.value); /* get bass fishing only : Tension Sensor ? */
         adc[3] = (UINT8)(in->fishing_reel.value);
         adc[5] = (UINT8)(in->fishing_stick_x.value);
         adc[4] = (UINT8)(in->fishing_stick_y.value);
      }

      /* Read out appropriate channel */
      data           = adc[m->adc_channel & 7];
      m->adc_channel = (m->adc_channel + 1) & 7;
      return data;

   default:
      break;
   }

   return 0xFF;  /* controls are active low */
}

static void write_inputs(model3_t *m, unsigned reg, UINT8 data)
{
   const inputs_t *in   = m->inputs;
   const uint32_t games = m->game.inputs;
   switch (reg&0x3F)
   {
   case 0:
      eeprom_write(&m->eeprom, (data>>6)&1,(data>>7)&1,(data>>5)&1);
      m->input_bank = data;
      break;

   case 0x10:  /* Drive board */
      if (drive_board_attached(&m->drive_board))
         drive_board_write(&m->drive_board, data);
      if (NULL != m->outputs) /* TODO - check gameInputs */
         m->outputs->values[OUTPUT_RAW_DRIVE] = data;
      m->output_register[0] = data;
      break;

   case 0x14:  /* Lamp outputs (Daytona/Scud Race/Sega Rally/Le Mans 24) */
      if (NULL != m->outputs) /* TODO - check gameInputs */
      {
         m->outputs->values[OUTPUT_LAMP_START] = !!(data&0x04);
         m->outputs->values[OUTPUT_LAMP_VIEW1] = !!(data&0x08);
         m->outputs->values[OUTPUT_LAMP_VIEW2] = !!(data&0x10);
         m->outputs->values[OUTPUT_LAMP_VIEW3] = !!(data&0x20);
         m->outputs->values[OUTPUT_LAMP_VIEW4] = !!(data&0x40);
         m->outputs->values[OUTPUT_LAMP_LEADER] = !!(data&0x80);
         m->outputs->values[OUTPUT_RAW_LAMPS] = data;
      }
      m->output_register[1] = data;
      break;

   case 0x24:  /* Serial FIFO 1 */
      switch (data) /* Command */
      {
      case 0x00:    /* Light gun register select */
         m->gun_reg = m->serial_fifo2;
         break;
      case 0x87:    /* Read light gun register */
         m->serial_fifo1 = 0;  /* clear serial FIFO 1 */
         m->serial_fifo2 = 0;
         if (games & (GAME_INPUT_GUN1 | GAME_INPUT_GUN2))
         {
            switch (m->gun_reg)
            {
            case 0: /* Player 1 gun Y (low 8 bits) */
               m->serial_fifo2 = in->gun_y[0].value&0xFF;
               break;
            case 1: /* Player 1 gun Y (high 2 bits) */
               m->serial_fifo2 = (in->gun_y[0].value>>8)&3;
               break;
            case 2: /* Player 1 gun X (low 8 bits) */
               m->serial_fifo2 = in->gun_x[0].value&0xFF;
               break;
            case 3: /* Player 1 gun X (high 2 bits) */
               m->serial_fifo2 = (in->gun_x[0].value>>8)&3;
               break;
            case 4: /* Player 2 gun Y (low 8 bits) */
               m->serial_fifo2 = in->gun_y[1].value&0xFF;
               break;
            case 5: /* Player 2 gun Y (high 2 bits) */
               m->serial_fifo2 = (in->gun_y[1].value>>8)&3;
               break;
            case 6: /* Player 2 gun X (low 8 bits) */
               m->serial_fifo2 = in->gun_x[1].value&0xFF;
               break;
            case 7: /* Player 2 gun X (high 2 bits) */
               m->serial_fifo2 = (in->gun_x[1].value>>8)&3;
               break;
            case 8: /* Off-screen indicator (bit 0 = player 1, bit 1 = player 2, set indicates off screen) */
               m->serial_fifo2 = (in->trigger_offscreen[1]<<1)|in->trigger_offscreen[0];
               break;
            default:
               DebugLog("Unknown gun register: %X\n", m->gun_reg);
               break;
            }
         }
         break;
      default:
         DebugLog("Uknown command to serial FIFO: %02X\n", data);
         break;
      }
      break;
   case 0x28:  /* Serial FIFO 2 */
      m->serial_fifo2 = data;
      break;
   case 0x3C:
      m->adc_channel = data&7;
      break;
   default:
      break;
   }
}


/******************************************************************************
 Model 3 Security Device

 The security device is present in some games. Virtual On and Dirt Devils read
 tile pattern data from it. Spikeout calls a routine at PC=0x6FAC8 that writes/
 reads the security device and, if the return value in R3 is 0, prints "ILLEGAL
 ROM" and locks the game. Our habit of returning all 1's for unknown reads
 seems to help avoid this.
******************************************************************************/

static UINT16 read_security_ram(void *object, UINT32 addr)
{
   if (addr < 0x8000)
      return (UINT16)(*(const UINT32 *)&((const model3_t*)object)->security_ram[addr * 4] >> 16);
   return 0;
}

static UINT32 read_security(model3_t *m, unsigned reg)
{
   switch (reg)
   {
   case 0x00:  /* Status */
      return 0;
   case 0x1C:  /* Data */
      if (m->security_first_read)
      {
         m->security_first_read = false;
         return 0xFFFF0000;
      }
      else
      {
         return (UINT32)crypto_decrypt(&m->crypto) << 16;
      }
   default:
      DebugLog("Security read: reg=%X\n", reg);
      break;
   }

   return 0xFFFFFFFF;
}

static void write_security(model3_t *m, unsigned reg, UINT32 data)
{
   switch (reg)
   {
   case 0x10:
   case 0x14:
      crypto_set_address_low(&m->crypto, 0);
      crypto_set_address_high(&m->crypto, 0);
      m->security_first_read = true;
      break;
   case 0x18:
   {
      uint16_t subKey = (uint16_t)(data >> 16);
      subKey = ((subKey & 0xFF00) >> 8) | ((subKey & 0x00FF) << 8);
      crypto_set_subkey(&m->crypto, subKey);
      break;
   }
   default:
      DebugLog("Security write: reg=%X, data=%08X (PC=%08X, LR=%08X)\n", reg, data, ppc_get_pc(), ppc_get_lr());
      break;
   }
}


/******************************************************************************
 PCI Devices

 Unknown PCI devices are handled here.
******************************************************************************/

static UINT32 read_pci_config(void *object, unsigned device, unsigned reg,
      unsigned bits, unsigned offset)
{
   (void)object;
   (void)offset;
   if ((bits==8) || (bits==16))
   {
      DebugLog("Model 3: %d-bit PCI read request for reg=%02X\n", bits, reg);
      return 0;
   }

   switch (device)
   {
   case 16:  /* Used by Daytona 2 */
      switch (reg)
      {
      case 0: /* PCI vendor and device ID */
         return 0x182711DB;
      default:
         break;
      }
      break;
   default:
      break;
   }

   DebugLog("Model 3: PCI %d-bit write request for device=%d, reg=%02X\n", bits, device, reg);
   return 0;
}

static void write_pci_config(void *object, unsigned device, unsigned reg,
      unsigned bits, unsigned offset, UINT32 data)
{
   (void)object;
   (void)offset;
   DebugLog("Model 3: PCI %d-bit write request for device=%d, reg=%02X, data=%08X\n", bits, device, reg, data);
}


/******************************************************************************
 Model 3 System Registers

 NOTE: Different modules that generate IRQs, like the tilegen, Real3D, and
 SCSP, each call irq_assert() on their own.
******************************************************************************/

/* Set the CROM bank index (active low logic) */
static void set_crom_bank(model3_t *m, unsigned idx)
{
   m->crom_bank_reg = idx;
   idx = (~idx) & 0xF;
   m->crom_bank = &m->crom[0x800000 + (idx*0x800000)];
   DebugLog("CROM bank setting: %d (%02X), PC=%08X, LR=%08X\n", idx, m->crom_bank_reg, ppc_get_pc(), ppc_get_lr());
}

/*
 * The link to the sound board is a UART with a byte that is being sent and one that waits.
 * The next one can be written once that has got its turn.
 */
static bool midi_ready(const model3_t *m)
{
   return ppc_get_total_cycles() + m->midi_byte_cycles >= m->midi_sent;
}

static void send_midi(model3_t *m, UINT8 data)
{
   const UINT64 now = ppc_get_total_cycles();
   UINT64 time;

   m->midi_sent = (m->midi_sent > now ? m->midi_sent : now) + m->midi_byte_cycles;
   /* The sound board runs the same frame afterwards */
   time         = m->frame_cycles ? ((m->midi_sent - m->frame_start) << 16) / m->frame_cycles : 0;
   sound_board_write_midi(&m->sound_board, data, (UINT32)MIN(time, 0xFFFFFFFFu));
}

static UINT8 read_system_register(model3_t *m, unsigned reg)
{
   switch (reg&0x3F)
   {
   case 0x08:  /* CROM bank */
      return m->crom_bank_reg;
   case 0x14:  /* IRQ enable */
      return irq_read_enable(&m->irq);
   case 0x18:  /* IRQ pending */
      return irq_read_state(&m->irq);
   case 0x1C:  /* unknown (apparently expects some or all bits set) */
      return 0xFF;
   case 0x10:  /* JTAG Test Access Port */
      return jtag_read(&m->jtag) << 5;
   default:
      break;
   }

   return 0xFF;
}

static void write_system_register(model3_t *m, unsigned reg, UINT8 data)
{
   switch (reg&0x3F)
   {
   case 0x08:  /* CROM bank */
      set_crom_bank(m, data);
      break;
   case 0x14:  /* IRQ enable */
      irq_write_enable(&m->irq, data);
      DebugLog("IRQ ENABLE=%02X\n", data);
      break;
   case 0x18:  /* IRQ acknowledge */
      irq_deassert(&m->irq, data);
      DebugLog("IRQ ACK? %02X=%02X\n", reg, data);
      break;
   case 0x0C:  /* JTAG Test Access Port */
   {
      uint8_t tck = (data >> 6) & 1;
      uint8_t tms = (data >> 2) & 1;
      uint8_t tdi = (data >> 5) & 1;
      uint8_t trst = (data >> 7) & 1; /* not sure about this one (trst not required to exist by JTAG spec) */
      jtag_write(&m->jtag, tck, tms, tdi, trst);
      break;
   }
   case 0x0D:
   case 0x0E:
   case 0x0F:
   case 0x1C:  /* LED control */
      break;
   default:
      break;
   }
}


/******************************************************************************
 Address Space Access Handlers

 NOTE: Testing of some of the address ranges is not strict enough, especially
 for the MPC10x. Write32() handles the MPC10x most correctly.
******************************************************************************/

static UINT8 model3_read8(void *object, UINT32 addr)
{
   model3_t *m = (model3_t*)object;
   /* RAM (most frequently accessed) */
   if (addr<0x00800000)
      return m->ram[addr^3];

   /* Other */
   switch ((addr >> 24))
   {
   /* CROM */
   case 0xFF:
      if (addr < 0xFF800000)
         return m->crom_bank[(addr & 0x7FFFFF) ^ 3];
      else
         return m->crom[(addr & 0x7FFFFF) ^ 3];

   /* Real3D DMA */
   case 0xC2:
      return real3d_read_dma_register8(&m->gpu, addr & 0xFF);

   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr >> 16) & 0xFF)
      {
      /* Inputs */
      case 0x04:
         return read_inputs(m, addr & 0x3F);

      /* Sound Board */
      case 0x08:
         switch (addr & 0xf)
         {
         case 0x0:         /* MIDI data port */
            return 0x00;    /* Something to do with region locked in magtruck (0=locked, 1=unlocked). /!\ no effect if rom patch is activated! */
         case 0x4:         /* MIDI control port */
            return midi_ready(m) ? 0x83 : 0x82; /* bit 0: a byte can be written. The others are for the country check of magtruck. */
         default:
            return 0;
         }
         break;

      /* System registers */
      case 0x10:
         return read_system_register(m, addr & 0x3F);

      /* RTC */
      case 0x14:
         if ((addr & 3) == 1)  /* battery voltage test */
            return 0x03;
         else if ((addr & 3) == 0)
            return rtc_read(&m->rtc, (addr >> 2) & 0xF);
         return 0;

      /* Unknown */
      default:
         break;
      }

      break;

   /* Tile generator */
   case 0xF1:
      if (addr < 0xF1120000)
      {
         /* Tile generator accesses its RAM as little endian, no adjustment needed here */
         return tilegen_read_ram8(&m->tilegen, addr & 0x1FFFFF);
      }
      break;

   /* 53C810 SCSI */
   case 0xC0:  /* only on Step 1.x */
   if (m->run_net_board)
   {
      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
         return m->net_board.external[(addr & 0xFFFF) ^ 2];

      case 1: /* ioreg 32bits access in 16bits environment */
         if (addr > 0xc00101ff)
            DebugLog("Network board access is out of range: %08X\n", addr);
         return (UINT8)net_board_read_register(&m->net_board, (addr & 0x1FF) / 2);

      case 2:
      case 3:
         return m->net_ram[((addr & 0x1FFFF) / 2)];

      }
   }
   if (m->stepping > 0x15 || m->scsi.base_address != 0xC0)
      break;
   /* fall-through */
   case 0xF9:
   case 0xC1:
      return scsi_read(&m->scsi, addr&0xFF);

   /* Unknown */
   default:
      DebugLog("Model 3: unknown R8 : %x\n", addr >> 24);
      break;
   }

   DebugLog("PC=%08X\tread8 : %08X\n", ppc_get_pc(), addr);
   return 0xFF;
}

static UINT16 model3_read16(void *object, UINT32 addr)
{
   model3_t *m = (model3_t*)object;
   UINT16  data;

   if ((addr&1))
   {
      data =  model3_read8(m, addr+0)<<8;
      data |= model3_read8(m, addr+1);
      return data;
   }

   /* RAM (most frequently accessed) */
   if (addr<0x00800000)
      return *(UINT16 *) &m->ram[addr^2];

   /* Other */
   switch ((addr>>24))
   {
   /* CROM */
   case 0xFF:
      if (addr < 0xFF800000)
         return *(UINT16 *) &m->crom_bank[(addr&0x7FFFFF)^2];
      else
         return *(UINT16 *) &m->crom[(addr&0x7FFFFF)^2];

   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr>>16)&0xFF)
      {
      /* Backup RAM */
      case 0x0C:
      case 0x0D:
         return *(UINT16 *) &m->backup_ram[(addr&0x1FFFF)^2];

      /* Sound Board */
      case 0x08:
         break;

      /* MPC105 */
      case 0xC0:  /* F0C00CF8 */
         if (m->pci_bridge.model == 0x105)
            return mpc10x_read_data(&m->pci_bridge, 16,addr&3);
         break;

      /* MPC106 */
      case 0xE0:
      case 0xE1:
      case 0xE2:
      case 0xE3:
      case 0xE4:
      case 0xE5:
      case 0xE6:
      case 0xE7:
      case 0xE8:
      case 0xE9:
      case 0xEA:
      case 0xEB:
      case 0xEC:
      case 0xED:
      case 0xEE:
      case 0xEF:
         if (m->pci_bridge.model == 0x106)
            return mpc10x_read_data(&m->pci_bridge, 16,addr&3);
         break;

      /* Unknown */
      default:
         break;
      }

      break;

   /* Tile generator */
   case 0xF1:
      if (addr < 0xF1120000)
      {
         /* Tile generator accesses its RAM as little endian, no adjustment needed here */
         data = tilegen_read_ram16(&m->tilegen, addr&0x1FFFFF);
         return SWAP16(data);
      }
      break;

   case 0xc0: /* spikeout calls this */
   /*
    * interesting : poking @4 master to same value as slave (0x100) or simply !=0 -> connected and go in game, but freeze (prints comm error) as soon as players appear after the gate
    * sort of sync ack ? who writes this 16b value ?
    */
   {
      UINT16 result;
      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
         result = *(UINT16 *)&m->net_board.external[(addr & 0xFFFF) ^ 2];
         return SWAP16(result); /* result */
      default:
         DebugLog("Model 3: unknown R16 : %x (C0)\n", addr);
         break;
      }
   }
   break;
   /* Unknown */
   default:
      DebugLog("Model 3: unknown R16 : %x (%x)\n", addr, addr >> 24);
      break;
   }

   DebugLog("PC=%08X\tread16: %08X\n", ppc_get_pc(), addr);
   return 0xFFFF;
}

static UINT32 model3_read32(void *object, UINT32 addr)
{
   model3_t *m = (model3_t*)object;
   UINT32  data;

   if ((addr&3))
   {
      data =  (UINT32)model3_read16(m, addr+0)<<16;
      data |= model3_read16(m, addr+2);
      return data;
   }

   /* RAM (most frequently accessed) */
   if (addr < 0x00800000)
      return *(UINT32 *) &m->ram[addr];

   /* Other */
   switch ((addr>>24))
   {
   /* CROM */
   case 0xFF:
      if (addr < 0xFF800000)
         return *(UINT32 *) &m->crom_bank[(addr&0x7FFFFF)];
      else
         return *(UINT32 *) &m->crom[(addr&0x7FFFFF)];

   /* Real3D registers */
   case 0x84:
      data = real3d_read_register(&m->gpu, addr&0x3F);
      return SWAP32(data);

   /* Real3D DMA */
   case 0xC2:
      data = real3d_read_dma_register32(&m->gpu, addr&0xFF);
      return SWAP32(data);

   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr>>16)&0xFF)
      {
      /* Inputs */
      case 0x04:
         data =  (UINT32)read_inputs(m, (addr&0x3F)+0) << 24;
         data |= (UINT32)read_inputs(m, (addr&0x3F)+1) << 16;
         data |= read_inputs(m, (addr&0x3F)+2) << 8;
         data |= read_inputs(m, (addr&0x3F)+3) << 0;
         return data;

      /* Sound Board */
      case 0x08:
         break;

      /* Backup RAM */
      case 0x0C:
      case 0x0D:
         return *(UINT32 *) &m->backup_ram[(addr&0x1FFFF)];

      /* System registers */
      case 0x10:
         data =  (UINT32)read_system_register(m, (addr&0x3F)+0) << 24;
         data |= (UINT32)read_system_register(m, (addr&0x3F)+1) << 16;
         data |= read_system_register(m, (addr&0x3F)+2) << 8;
         data |= read_system_register(m, (addr&0x3F)+3) << 0;
         return data;

      /* MPC105 */
      case 0xC0:  /* F0C00CF8 */
         if (m->pci_bridge.model == 0x105)
            return mpc10x_read_data(&m->pci_bridge, 32,0);
         break;

      /* MPC106 */
      case 0xE0:
      case 0xE1:
      case 0xE2:
      case 0xE3:
      case 0xE4:
      case 0xE5:
      case 0xE6:
      case 0xE7:
      case 0xE8:
      case 0xE9:
      case 0xEA:
      case 0xEB:
      case 0xEC:
      case 0xED:
      case 0xEE:
      case 0xEF:
         if (m->pci_bridge.model == 0x106)
            return mpc10x_read_data(&m->pci_bridge, 32,0);
         break;

      /* RTC */
      case 0x14:
         data = ((UINT32)rtc_read(&m->rtc, (addr>>2)&0xF) << 24);
         data |= 0x00030000; /* set these bits to pass battery voltage test */
         return data;

      /* Security board RAM */
      case 0x18:
      case 0x19:
         return *(UINT32 *) &m->security_ram[(addr&0x1FFFF)];  /* so far, only 32-bit access observed, so we use little endian access */

      /* Security board registers */
      case 0x1A:
         return read_security(m, addr&0x3F);

      /* Unknown */
      default:
         break;
      }

      break;

   /* Tile generator */
   case 0xF1:
      /* Tile generator accesses its RAM as little endian, must flip for big endian PowerPC */
      if (addr < 0xF1120000)
      {
         data = tilegen_read_ram32(&m->tilegen, addr&0x1FFFFF);
         return SWAP32(data);
      }
      else if ((addr>=0xF1180000) && (addr<0xF1180100))
      {
         data = tilegen_read_register(&m->tilegen, addr & 0xFF);
         return SWAP32(data);
      }

      break;

   /* 53C810 SCSI */
   case 0xC0:  /* only on Step 1.x */
      if (m->run_net_board)
      {
         UINT32 result;

         switch ((addr & 0x3ffff) >> 16)
         {
         case 0:
            result = *(UINT32 *)&m->net_board.external[addr & 0xFFFF];
            result = SWAP32(result);
            return ((result << 16) | (result >> 16));

         case 1: /* ioreg 32bits access to 16bits range */
            if (addr > 0xc00101ff)
               DebugLog("Network board access is out of range: %08X\n", addr);

            result = net_board_read_register(&m->net_board, (addr & 0x1FF) / 2);
            return SWAP32(result);

         case 2:
         case 3:
            result = *(UINT16 *)&m->net_ram[(addr & 0x1FFFF) / 2];
            return SWAP32(result); /* result */

         }

      }
      if (m->stepping > 0x15 || m->scsi.base_address != 0xC0)
         break;
      /* fall-through */
   case 0xF9:
   case 0xC1:
      data =  ((UINT32)scsi_read(&m->scsi, (addr+0)&0xFF) << 24);
      data |= ((UINT32)scsi_read(&m->scsi, (addr+1)&0xFF) << 16);
      data |= (scsi_read(&m->scsi, (addr+2)&0xFF) << 8);
      data |= (scsi_read(&m->scsi, (addr+3)&0xFF) << 0);
      return data;

   /* Unknown */
   default:
      DebugLog("Model 3: unknown R32 : %x\n", addr >> 24);
      break;
   }

   DebugLog("PC=%08X\tread32: %08X\n", ppc_get_pc(), addr);
   return 0xFFFFFFFF;
}

static UINT64 model3_read64(void *object, UINT32 addr)
{
   model3_t *m = (model3_t*)object;
   UINT64  data;

   data = model3_read32(m, addr+0);
   data <<= 32;
   data |= model3_read32(m, addr+4);
   return data;
}

static void model3_write8(void *object, UINT32 addr, UINT8 data)
{
   model3_t *m = (model3_t*)object;
   /* RAM (most frequently accessed) */
   if (addr < 0x00800000)
   {
      m->ram[addr^3] = data;
      return;
   }

   /* Other */
   switch ((addr>>24))
   {
   /* Real3D DMA */
   case 0xC2:
      real3d_write_dma_register8(&m->gpu, addr&0xFF,data);
      break;

   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr>>16)&0xFF)
      {
      /* Inputs */
      case 0x04:
         write_inputs(m, addr&0x3F,data);
         break;

      /* Sound Board */
      case 0x08:
         if ((addr & 0xF) == 0)      /* MIDI data port */
         {
            send_midi(m, data);
            irq_deassert(&m->irq, 0x40);
         }
         else if ((addr & 0xF) == 4) /* MIDI control port */
         {
            m->midi_control = data;
            if ((data & 0x20) == 0)
               irq_deassert(&m->irq, 0x40);
         }
         break;

      /* Backup RAM */
      case 0x0C:
      case 0x0D:
         m->backup_ram[(addr&0x1FFFF)^3] = data;
         break;

      /* System registers */
      case 0x10:
         write_system_register(m, addr&0x3F,data);
         break;

      /* RTC (writes are not emulated) */
      case 0x14:
         break;

      /* Unknown */
      default:
         break;
      }

      DebugLog("PC=%08X\twrite8 : %08X=%02X\n", ppc_get_pc(), addr, data);
      break;

   /* Tile generator */
   case 0xF1:
      if (addr < 0xF1120000)
      {
         /* Tile generator accesses its RAM as little endian, no adjustment needed here */
         tilegen_write_ram8(&m->tilegen, addr&0x1FFFFF, data);
         break;
      }
      goto Unknown8;

   /* MPC105 */
   case 0xF8:
      if (m->pci_bridge.model == 0x105)
         mpc10x_write_register(&m->pci_bridge, addr&0xFF,data);
      break;

   /* 53C810 SCSI */
   case 0xC0:  /* only on Step 1.x */
      if (m->run_net_board)
      {

         switch ((addr & 0x3ffff) >> 16)
         {
         case 0:
            m->net_board.external[(addr & 0xFFFF) ^ 2] = data;
            break;

         case 1: /* ioreg 32bits access to 16bits range */
            if (addr > 0xc00101ff)
               DebugLog("Network board access is out of range: %08X\n", addr);

            net_board_write_register(&m->net_board, (addr & 0x1FF) / 2, data);
            break;

         case 2:
         case 3:
            *(UINT8 *)&m->net_ram[(addr & 0x1FFFF)/2] = data;
            break;

         }

         break;
      }
      if (m->stepping > 0x15 || m->scsi.base_address != 0xC0)
         break;
      /* fall-through */
   case 0xF9:
   case 0xC1:
      scsi_write(&m->scsi, addr&0xFF,data);
      break;

   /* Unknown: */
   default:
   Unknown8:
      DebugLog("PC=%08X\twrite8 : %08X=%02X\n", ppc_get_pc(), addr, data);
      break;
   }
}

static void model3_write16(void *object, UINT32 addr, UINT16 data)
{
   model3_t *m = (model3_t*)object;
   if ((addr&1))
   {
      model3_write8(m, addr+0,data>>8);
      model3_write8(m, addr+1,data&0xFF);
      return;
   }

   /* RAM (most frequently accessed) */
   if (addr < 0x00800000)
   {
      *(UINT16 *) &m->ram[addr^2] = data;
      return;
   }

   /* Other */
   switch ((addr>>24))
   {
   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr>>16)&0xFF)
      {
      /* Sound Board */
      case 0x08:
         break;

      /* Backup RAM */
      case 0x0C:
      case 0x0D:
         *(UINT16 *) &m->backup_ram[(addr&0x1FFFF)^2] = data;
         break;

      /* MPC105 */
      case 0xC0:  /* F0C00CF8 */
         if (m->pci_bridge.model == 0x105)
            mpc10x_write_data(&m->pci_bridge, 16,addr&2,data);
         break;

      /* Unknown */
      default:
         break;
      }

      DebugLog("PC=%08X\twrite16 : %08X=%04X\n", ppc_get_pc(), addr, data);
      break;

   /* Tile generator */
   case 0xF1:
      if (addr < 0xF1120000)
      {
         /* Tile generator accesses its RAM as little endian, no adjustment needed here */
         tilegen_write_ram16(&m->tilegen, addr&0x1FFFFF, SWAP16(data));
         break;
      }
      goto Unknown16;

   /* MPC105 */
   case 0xF8:
      if (m->pci_bridge.model == 0x105)
      {
         /* Write in big endian order, like a real PowerPC */
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+0,data>>8);
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+1,data&0xFF);
      }
      break;

   case 0xC0: /* skichamp only */


      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
         *(UINT16 *)&m->net_board.external[(addr & 0xFFFF) ^ 2] = SWAP16(data);
         break;

      default:
         break;
      }

      break;

   /* Unknown */
   default:
   Unknown16:
      DebugLog("PC=%08X\twrite16: %08X=%04X\n", ppc_get_pc(), addr, data);
      break;
   }
}

static void model3_write32(void *object, UINT32 addr, UINT32 data)
{
   model3_t *m = (model3_t*)object;
   if ((addr&3))
   {
      model3_write16(m, addr+0,data>>16);
      model3_write16(m, addr+2,data);
      return;
   }

   /* RAM (most frequently accessed) */
   if (addr<0x00800000)
   {
      *(UINT32 *) &m->ram[addr] = data;
      return;
   }

   /* Other */
   switch ((addr>>24))
   {
   /* Real3D trigger */
   case 0x88:  /* 88000000 */
      real3d_flush(&m->gpu);
      break;

   /* Real3D low culling RAM */
   case 0x8C:  /* 8C000000-8C400000 */
      real3d_write_low_culling_ram(&m->gpu, addr&0x3FFFFF,SWAP32(data));
      break;

   /* Real3D high culling RAM */
   case 0x8E:  /* 8E000000-8E100000 */
      real3d_write_high_culling_ram(&m->gpu, addr&0xFFFFF,SWAP32(data));
      break;

   /* Real3D texture port */
   case 0x90:  /* 90000000-90?????? */
      real3d_write_texture_port(&m->gpu, addr&0xFF,SWAP32(data));
      break;

   /* Real3D texture FIFO */
   case 0x94:  /* 94000000-94100000 */
      real3d_write_texture_fifo(&m->gpu, SWAP32(data));
      break;

   /* Real3D polygon RAM */
   case 0x98:  /* 98000000-98400000 */
      real3d_write_polygon_ram(&m->gpu, addr&0x3FFFFF,SWAP32(data));
      break;

   /* Real3D configuration registers */
   case 0x9C:  /* 9Cxxxxxx */
      real3d_write_configuration_register(&m->gpu, addr, SWAP32(data));
      break;

   /* Real3D DMA */
   case 0xC2:  /* C2000000-C2000100 */
      real3d_write_dma_register32(&m->gpu, addr&0xFF,SWAP32(data));
      break;

   /* Various */
   case 0xF0:
   case 0xFE:  /* mirror */

      switch ((addr>>16)&0xFF)
      {
      /* Inputs */
      case 0x04:
         write_inputs(m, (addr&0x3F)+0,(data>>24)&0xFF);
         write_inputs(m, (addr&0x3F)+1,(data>>16)&0xFF);
         write_inputs(m, (addr&0x3F)+2,(data>>8)&0xFF);
         write_inputs(m, (addr&0x3F)+3,(data>>0)&0xFF);
         break;

      /* Sound Board */
      case 0x08:
         break;

      /* Backup RAM */
      case 0x0C:
      case 0x0D:
         *(UINT32 *) &m->backup_ram[(addr&0x1FFFF)] = data;
         break;

      /* MPC105 */
      case 0x80:  /* F0800CF8 */
         if (m->pci_bridge.model == 0x105)
            mpc10x_write_address(&m->pci_bridge, data);
         break;

      /* MPC105/106 */
      case 0xC0: case 0xD0: case 0xE0:
      case 0xC1: case 0xD1: case 0xE1:
      case 0xC2: case 0xD2: case 0xE2:
      case 0xC3: case 0xD3: case 0xE3:
      case 0xC4: case 0xD4: case 0xE4:
      case 0xC5: case 0xD5: case 0xE5:
      case 0xC6: case 0xD6: case 0xE6:
      case 0xC7: case 0xD7: case 0xE7:
      case 0xC8: case 0xD8: case 0xE8:
      case 0xC9: case 0xD9: case 0xE9:
      case 0xCA: case 0xDA: case 0xEA:
      case 0xCB: case 0xDB: case 0xEB:
      case 0xCC: case 0xDC: case 0xEC:
      case 0xCD: case 0xDD: case 0xED:
      case 0xCE: case 0xDE: case 0xEE:
      case 0xCF: case 0xDF: case 0xEF:
         if ((m->pci_bridge.model == 0x105) && (addr>=0xF0C00CF8) && (addr<0xF0C00D00))    /* MPC105 */
            mpc10x_write_data(&m->pci_bridge, 32,0,data);
         else if ((m->pci_bridge.model == 0x106) && (addr>=0xFEC00000) && (addr<0xFEE00000)) /* MPC106 */
            mpc10x_write_address(&m->pci_bridge, data);
         else if ((m->pci_bridge.model == 0x106) && (addr>=0xFEE00000) && (addr<0xFEF00000)) /* MPC106 */
            mpc10x_write_data(&m->pci_bridge, 32,0,data);
         break;

      /* System registers */
      case 0x10:
         write_system_register(m, (addr&0x3F)+0,(data>>24)&0xFF);
         write_system_register(m, (addr&0x3F)+1,(data>>16)&0xFF);
         write_system_register(m, (addr&0x3F)+2,(data>>8)&0xFF);
         write_system_register(m, (addr&0x3F)+3,(data>>0)&0xFF);
         break;

      /* RTC (writes are not emulated) */
      case 0x14:
         break;

      /* Security board RAM */
      case 0x18:
      case 0x19:
         *(UINT32 *) &m->security_ram[(addr&0x1FFFF)] = data;
         break;

      /* Security board registers */
      case 0x1A:
         write_security(m, addr&0x3F,data);
         break;

      /* Unknown */
      default:
         break;
      }

      DebugLog("PC=%08X\twrite32: %08X=%08X\n", ppc_get_pc(), addr, data);
      break;

   /* Tile generator */
   case 0xF1:
      if (addr < 0xF1120000)
      {
         /* Tile generator accesses its RAM as little endian, must flip for big endian PowerPC */
         data = SWAP32(data);
         tilegen_write_ram32(&m->tilegen, addr&0x1FFFFF,data);
         break;
      }
      else if ((addr>=0xF1180000) && (addr<0xF1180100))
      {
         tilegen_write_register(&m->tilegen, addr&0xFF,SWAP32(data));
         if (addr == 0xf118000c) {
            real3d_tilegen_draw_frame(&m->gpu, SWAP32(data));
         }
         break;
      }

      goto Unknown32;

   /* MPC105 */
   case 0xF8:  /* F8FFF000-F8FFF0FF */
      if (m->pci_bridge.model == 0x105)
      {
         /* Write in big endian order, like a real PowerPC */
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+0,(data>>24)&0xFF);
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+1,(data>>16)&0xFF);
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+2,(data>>8)&0xFF);
         mpc10x_write_register(&m->pci_bridge, (addr&0xFF)+3,data&0xFF);
      }
      break;

   /* 53C810 SCSI */
   case 0xC0:  /* step 1.x only */
      if (m->run_net_board)
      {
         UINT32 temp;
         switch ((addr & 0x3ffff) >> 16)
         {
         case 0:
            temp = SWAP32(data);
            *(UINT32 *)&m->net_board.external[addr & 0xFFFF] = (temp << 16) | (temp >> 16);
            break;

         case 1: /* ioreg 32bits access to 16bits range */
            if (addr > 0xc00101ff)
               DebugLog("Network board access is out of range: %08X\n", addr);

            net_board_write_register(&m->net_board, (addr & 0x1FF) / 2, SWAP16(data >> 16));
            break;

         case 2:
         case 3:
            *(UINT16 *)&m->net_ram[((addr & 0x1FFFF) / 2)] = SWAP16(data >> 16);
            break;

         }

         break;
      }
      if (m->stepping > 0x15 || m->scsi.base_address != 0xC0)
         break;
      /* fall-through */
   case 0xF9:
   case 0xC1:
      scsi_write(&m->scsi, (addr&0xFF)+0,(data>>24)&0xFF);
      scsi_write(&m->scsi, (addr&0xFF)+1,(data>>16)&0xFF);
      scsi_write(&m->scsi, (addr&0xFF)+2,(data>>8)&0xFF);
      scsi_write(&m->scsi, (addr&0xFF)+3,data&0xFF);
      break;

   /* Unknown */
   default:
   Unknown32:
         if (m->run_net_board) DebugLog("Model 3: unknown W32 : %x (%x) data=%d\n", addr,addr >> 24,data);
      DebugLog("PC=%08X\twrite32: %08X=%08X\n", ppc_get_pc(), addr, data);
      break;
   }
}

static void model3_write64(void *object, UINT32 addr, UINT64 data)
{
   model3_t *m = (model3_t*)object;
      model3_write32(m, addr+0, (UINT32) (data>>32));
      model3_write32(m, addr+4, (UINT32) data);
}


/******************************************************************************
 Save States and NVRAM
******************************************************************************/

/* The text of the blocks is part of what has been saved so far */
#define BLOCK_COMMENT "Src/Model3/Model3.cpp"
#define OUTPUT_BLOCK  "Model 3 Outputs"
#define MIDI_MAX_BUSY 0x1000000  /* two bytes at any frequency there is */

static void transfer_outputs(model3_t *m, blockfile_t *file)
{
   blockfile_transfer(file, m->output_register, sizeof(m->output_register));
   blockfile_transfer_bool(file, &m->gpus_ready);
}

void model3_save_state(model3_t *m, blockfile_t *file)
{
   const int32_t security_first_read = m->security_first_read;

   blockfile_new_block(file, "Model 3", BLOCK_COMMENT);
   blockfile_write(file, &m->input_bank, sizeof(m->input_bank));
   blockfile_write(file, &m->serial_fifo1, sizeof(m->serial_fifo1));
   blockfile_write(file, &m->serial_fifo2, sizeof(m->serial_fifo2));
   blockfile_write(file, &m->gun_reg, sizeof(m->gun_reg));
   blockfile_write(file, &m->adc_channel, sizeof(m->adc_channel));
   blockfile_write(file, &m->crom_bank_reg, sizeof(m->crom_bank_reg));
   blockfile_write(file, &m->security_ptr, sizeof(m->security_ptr));
   blockfile_write(file, m->ram, RAM_SIZE);
   blockfile_write(file, m->backup_ram, BACKUP_RAM_SIZE);
   blockfile_write(file, m->security_ram, SECURITY_RAM_SIZE);
   blockfile_write(file, &m->midi_control, sizeof(m->midi_control));
   blockfile_write(file, &security_first_read, sizeof(security_first_read));

   {
      const UINT64 now       = ppc_get_total_cycles();
      const UINT32 midi_busy = m->midi_sent > now ? (UINT32)(m->midi_sent - now) : 0;
      blockfile_new_block(file, "Sound Board UART", BLOCK_COMMENT);
      blockfile_write(file, &midi_busy, sizeof(midi_busy));
   }
   blockfile_new_block(file, OUTPUT_BLOCK, BLOCK_COMMENT);
   transfer_outputs(m, file);

   ppc_save_state(file);
   irq_save_state(&m->irq, file);
   mpc10x_save_state(&m->pci_bridge, file);
   scsi_save_state(&m->scsi, file);
   eeprom_save_state(&m->eeprom, file, EEPROM_BLOCK);
   tilegen_save_state(&m->tilegen, file);
   if (m->gpu_multi_threaded)
      tilegen_save_frame(&m->tilegen, file);   /* it is rendered with the next one */
   real3d_save_state(&m->gpu, file);
   sound_board_save_state(&m->sound_board, file);   /* and the DSB */
   drive_board_save_state(&m->drive_board, file);
   crypto_save_state(&m->crypto, file);
   jtag_save_state(&m->jtag, file);
   rtc_save_state(&m->rtc, file);
   /* Whether it is connected or not, for the size to be the same */
   if (m->game.netboard_present && m->net_board.family)
      net_board_save_state(&m->net_board, file);
}

void model3_load_state(model3_t *m, blockfile_t *file)
{
   int32_t security_first_read = 1;

   if (!blockfile_find_block(file, "Model 3"))
   {
      ErrorLog("Unable to load Model 3 core state. Save state file is corrupt.");
      return;
   }
   blockfile_read(file, &m->input_bank, sizeof(m->input_bank));
   blockfile_read(file, &m->serial_fifo1, sizeof(m->serial_fifo1));
   blockfile_read(file, &m->serial_fifo2, sizeof(m->serial_fifo2));
   blockfile_read(file, &m->gun_reg, sizeof(m->gun_reg));
   blockfile_read(file, &m->adc_channel, sizeof(m->adc_channel));
   blockfile_read(file, &m->crom_bank_reg, sizeof(m->crom_bank_reg));
   m->adc_channel &= 7;
   set_crom_bank(m, m->crom_bank_reg & 0xFF);
   blockfile_read(file, &m->security_ptr, sizeof(m->security_ptr));
   blockfile_read(file, m->ram, RAM_SIZE);
   blockfile_read(file, m->backup_ram, BACKUP_RAM_SIZE);
   blockfile_read(file, m->security_ram, SECURITY_RAM_SIZE);
   blockfile_read(file, &m->midi_control, sizeof(m->midi_control));
   blockfile_read(file, &security_first_read, sizeof(security_first_read));
   m->security_first_read = security_first_read != 0;

   /* Older states are taken to have a frame, and the outputs off */
   m->output_register[0] = 0;
   m->output_register[1] = 0;
   m->gpus_ready         = true;
   if (blockfile_find_block(file, OUTPUT_BLOCK))
      transfer_outputs(m, file);

   real3d_load_state(&m->gpu, file);
   tilegen_load_state(&m->tilegen, file);
   m->tiles_changed = !m->gpu_multi_threaded;
   if (m->gpu_multi_threaded)
   {
      tilegen_load_frame(&m->tilegen, file);
      if (m->render2d)
         render2d_attach_draw_buffers(m->render2d, m->tilegen.shown[0], m->tilegen.shown[1]);
   }
   eeprom_load_state(&m->eeprom, file, EEPROM_BLOCK);
   scsi_load_state(&m->scsi, file);
   mpc10x_load_state(&m->pci_bridge, file);
   irq_load_state(&m->irq, file);
   ppc_load_state(file);
   if (!blockfile_find_block(file, PPC_INTERRUPT_BLOCK))
      irq_assert(&m->irq, 0);    /* the line as the controller has it */
   m->midi_sent = 0;
   if (blockfile_find_block(file, "Sound Board UART"))
   {
      UINT32 midi_busy = 0;
      blockfile_read(file, &midi_busy, sizeof(midi_busy));
      m->midi_sent     = ppc_get_total_cycles() + MIN(midi_busy, MIDI_MAX_BUSY);
   }
   sound_board_load_state(&m->sound_board, file);
   drive_board_load_state(&m->drive_board, file);
   crypto_load_state(&m->crypto, file);
   jtag_load_state(&m->jtag, file);
   rtc_load_state(&m->rtc, file);
   if (m->game.netboard_present && m->net_board.family)
      net_board_load_state(&m->net_board, file);
}

void model3_save_nvram(model3_t *m, blockfile_t *file)
{
   eeprom_save_state(&m->eeprom, file, EEPROM_BLOCK);
   blockfile_new_block(file, "Backup RAM", BLOCK_COMMENT);
   blockfile_write(file, m->backup_ram, BACKUP_RAM_SIZE);
}

void model3_load_nvram(model3_t *m, blockfile_t *file)
{
   eeprom_load_state(&m->eeprom, file, EEPROM_BLOCK);
   if (!blockfile_find_block(file, "Backup RAM"))
   {
      ErrorLog("Unable to load Model 3 backup RAM. NVRAM file is corrupt.");
      return;
   }
   blockfile_read(file, m->backup_ram, BACKUP_RAM_SIZE);
}

void model3_clear_nvram(model3_t *m)
{
   memset(m->backup_ram, 0, BACKUP_RAM_SIZE);
   eeprom_clear(&m->eeprom);
}


/******************************************************************************
 Frames
******************************************************************************/

/* Cycles of the CPU, or the closest thing to them, and only for the timing overlay */
static UINT64 timing_ticks(void)
{
   return g_options.timing_overlay ? (UINT64)cpu_features_get_perf_counter() : 0;
}

/* The core option goes before the settings, and those before what the board has */
static unsigned ppc_frequency(const model3_t *m)
{
   unsigned mhz = g_options.ppc_frequency > 0 ? (unsigned)g_options.ppc_frequency
      : config_get_unsigned(m->config, "PowerPCFrequency", 0);
   if (!mhz)
      mhz = m->stepping == 0x10 ? 66 : m->stepping == 0x15 ? 100 : 166;
   return mhz * 1000000;
}

/* The vertical blank, once there is a frame to show. The rest of its cycles come last. */
/*
 * The interrupt of the link to the sound board says that it is ready for a byte. Bit 0x20 of
 * its control port enables it. Often games will write 0x27, send a series of commands, and
 * write 0x06 to stop. Others, like Star Wars Trilogy and Sega Rally 2, enable interrupts at
 * the beginning by writing 0x37 and then disable and enable the IRQ to control command
 * output, so none are made while it is disabled. Returns whether they are wanted.
 */
static bool update_midi_irq(model3_t *m)
{
   if (!(m->midi_control & 0x20) || !(irq_read_enable(&m->irq) & 0x40))
      return false;
   if (midi_ready(m))
      irq_assert(&m->irq, 0x40);
   return true;
}

static void run_vblank(model3_t *m, int cycles)
{
   tilegen_begin_vblank(&m->tilegen);
   real3d_begin_vblank(&m->gpu);

   /* Run until IRQ2 is acknowledged. Ski Champ can hang if the MIDI control port is
    * looked at too early and MIDI interrupts pending before the next IRQ2 are missed. */
   while ((irq_read_enable(&m->irq) & 0x2) && (irq_read_state(&m->irq) & 0x2) && cycles > 1000)
   {
      ppc_execute(1000);
      cycles -= 1000;
   }

   while (cycles > 0 && update_midi_irq(m))
   {
      const UINT64 now = ppc_get_total_cycles();
      /* Some time to answer it, or until the next one */
      const int wait   = midi_ready(m) ? 1000 : (int)(m->midi_sent - m->midi_byte_cycles - now);
      const int step   = MIN(cycles, wait);
      ppc_execute(step);
      cycles -= step;
   }

   if (cycles > 0)
      ppc_execute(cycles);
   irq_assert(&m->irq, 0x0D);
   real3d_end_vblank(&m->gpu);
}

static void run_main_board_frame(model3_t *m, bool skip_render)
{
   const UINT64 start          = timing_ticks();
   const unsigned ppc_cycles   = ppc_frequency(m);
   const unsigned line_cycles  = (unsigned)((float)ppc_cycles / FRAME_RATE) / FRAME_LINES;
   UINT32 flip_line;
   unsigned line, below;

   m->frame_start  = ppc_get_total_cycles();
   m->frame_cycles = line_cycles * FRAME_LINES;
   /* 31250 Hz, with a start and a stop bit */
   m->midi_byte_cycles = ppc_cycles / 3125;

   rtc_run_frame(&m->rtc);

   /*
    * The timer registers run at the speed the PowerPC is emulated at, so that the
    * frequency a game observes is about right. The Virtua Striker 2 games are too slow
    * otherwise; the speed of others depends more on the ping-pong bit below.
    */
   ppc_set_timer_ratio(ppc_get_bus_freq_multipler() * 2 * ppc_cycles / ppc_get_cycles_per_sec());

   if (m->gpus_ready)
      run_vblank(m, (int)(line_cycles * (FRAME_LINES - DISPLAY_LINES)));

   /*
    * Games start on a new frame once the ping-pong buffers have been flipped, which a
    * status bit says. Register 0x08 of the tile generator has the number of displayed
    * lines before that. Most set it to 238 or 239, 66% of the frame after IRQ2, some to
    * a higher value.
    */
   flip_line = tilegen_read_register(&m->tilegen, 0x08);

   for (line = 0; line < DISPLAY_LINES; line++)
   {
      if (line == flip_line)
         real3d_flip_ping_pong_bit(&m->gpu);
      /* As on the System 24, at the start of the last line and not at its end. The
       * Lost World locks up without it. */
      if (line == DISPLAY_LINES - 1)
         irq_assert(&m->irq, 0x02);
      if (!skip_render)
      {
         tilegen_draw_line(&m->tilegen, line);
         if (line == DISPLAY_LINES - 1)
            for (below = DISPLAY_LINES; below < TILEGEN_HEIGHT; below++)
               tilegen_draw_line(&m->tilegen, (int)below);
      }
      update_midi_irq(m);
      ppc_execute((int)line_cycles);
   }

   m->timings.ppc = timing_ticks() - start;
}

/* Hands what the main board has made of a frame to the renderers. The PowerPC must
 * not be running. */
static void sync_gpus(model3_t *m)
{
   const UINT64 start = timing_ticks();

   real3d_sync_snapshots(&m->gpu);
   tilegen_sync_snapshots(&m->tilegen);
   m->tiles_changed = false;
   render2d_attach_draw_buffers(m->render2d, m->tilegen.shown[0], m->tilegen.shown[1]);
   m->gpus_ready = true;

   m->timings.sync = timing_ticks() - start;
}

void model3_render_frame(model3_t *m)
{
   const UINT64 start = timing_ticks();

   if (m->gpus_ready)
   {
      if (m->tiles_changed)
      {
         /* Rendered again without having been run */
         tilegen_redraw_frame(&m->tilegen);
         render2d_attach_draw_buffers(m->render2d, m->tilegen.shown[0], m->tilegen.shown[1]);
         m->tiles_changed = false;
      }
      render2d_set_wide_background(m->render2d, config_get_bool(m->config, "WideBackground", false));
      real3d_begin_frame(&m->gpu);
      render2d_pre_render_frame(m->render2d);
      render2d_render_frame_bottom(m->render2d);
      real3d_render_frame(&m->gpu);
      render2d_render_frame_top(m->render2d);
      super_aa_draw(m->super_aa);
   }
   video_end_frame();

   m->timings.render = timing_ticks() - start;
}

static void run_sound_board_frame(model3_t *m)
{
   UINT64 start;

   /* It is set when content is loaded. Without it the frame is silent. */
   if (!config_get_bool(m->config, "EmulateSound", false))
   {
      memset(m->audio, 0, m->audio_frames * 2 * sizeof(*m->audio));
      return;
   }
   start = timing_ticks();
   sound_board_run_frame(&m->sound_board, m->audio, m->audio_frames,
         config_get_int(m->config, "SoundVolume", 0),
         config_get_int(m->config, "MusicVolume", 0),
         config_get_bool(m->config, "FlipStereo", false));
   m->timings.sound = timing_ticks() - start;
}

/* What the threads of the boards run for each frame */

static void main_board_thread(void *data)
{
   model3_t *m = (model3_t*)data;
   run_main_board_frame(m, m->skip_render);
}

static void sound_board_thread(void *data)
{
   run_sound_board_frame((model3_t*)data);
}

static void drive_board_thread(void *data)
{
   drive_board_run_frame(&((model3_t*)data)->drive_board);
}

/* Without threads to be had everything runs in the caller's from then on */
static bool start_threads(model3_t *m)
{
   if (m->threads_started)
      return true;

   if (     (m->gpu_multi_threaded
               && !board_thread_start(&m->main_thread, main_board_thread, m))
         || !board_thread_start(&m->sound_thread, sound_board_thread, m)
         || (drive_board_attached(&m->drive_board)
               && !board_thread_start(&m->drive_thread, drive_board_thread, m)))
   {
      ErrorLog("Unable to start the board threads. Switching back to single-threaded mode.");
      board_thread_stop(&m->main_thread);
      board_thread_stop(&m->sound_thread);
      board_thread_stop(&m->drive_thread);
      m->multi_threaded = false;
      return false;
   }

   m->threads_started = true;
   return true;
}

void model3_wait(model3_t *m)
{
   if (!m || !m->threads_started)
      return;
   board_thread_wait(&m->main_thread);
   board_thread_wait(&m->sound_thread);
   board_thread_wait(&m->drive_thread);
}

void model3_run_frame(model3_t *m, bool skip_render, INT16 *audio, unsigned audio_frames)
{
   const UINT64 start = timing_ticks();

   m->audio        = audio;
   m->audio_frames = audio_frames;
   real3d_begin_run(&m->gpu);

   if (m->multi_threaded && start_threads(m))
   {
      const bool attached = drive_board_attached(&m->drive_board);

      m->skip_render = skip_render;
      if (m->gpu_multi_threaded)
         board_thread_post(&m->main_thread);

      /*
       * The sound and the drive board run their frame once the main board has sent them all
       * the commands of its own and has read what they answered to those before, as they do
       * without threads: nothing depends on how fast any of them is.
       */
      if (!m->gpu_multi_threaded)
      {
         run_main_board_frame(m, skip_render);
         board_thread_post(&m->sound_thread);
         if (attached)
            board_thread_post(&m->drive_thread);
         if (!skip_render)
            sync_gpus(m);
      }

      if (!skip_render)
         model3_render_frame(m);

      board_thread_wait(&m->main_thread);
      if (m->gpu_multi_threaded)
      {
         board_thread_post(&m->sound_thread);
         if (attached)
            board_thread_post(&m->drive_thread);
      }
      board_thread_wait(&m->drive_thread);

      /* What has been rendered was the frame before, now this one is ready */
      if (m->gpu_multi_threaded && !skip_render)
         sync_gpus(m);

      net_board_run_frame(&m->net_board);

      /* The frame's audio is complete when the frame is */
      board_thread_wait(&m->sound_thread);
   }
   else
   {
      run_main_board_frame(m, skip_render);
      if (!skip_render)
      {
         sync_gpus(m);
         model3_render_frame(m);
      }
      run_sound_board_frame(m);
      if (drive_board_attached(&m->drive_board))
         drive_board_run_frame(&m->drive_board);
      net_board_run_frame(&m->net_board);
   }

   m->timings.frame = timing_ticks() - start;
}


/******************************************************************************
 Drive Board

 What the drive board has of the machine: the position of the wheel, of the
 stick or of the ski poles, the motors behind them, and the digits of a
 billboard. From the drive board's thread when there is one.
******************************************************************************/

static const input_t *drive_axis(const model3_t *m, unsigned axis)
{
   if (!m->inputs)
      return NULL;
   switch (m->drive_board.type)
   {
      case DRIVE_BOARD_TYPE_WHEEL:
      case DRIVE_BOARD_TYPE_DIRECT_WHEEL:
         return &m->inputs->steering;
      case DRIVE_BOARD_TYPE_JOYSTICK:
         return axis == DRIVE_AXIS_Y ? &m->inputs->analog_joy_y : &m->inputs->analog_joy_x;
      case DRIVE_BOARD_TYPE_SKI:
         return &m->inputs->ski_x;
      default:
         return NULL;
   }
}

static UINT8 drive_position(void *object, unsigned axis)
{
   const input_t *input = drive_axis((const model3_t*)object, axis);
   return input ? (UINT8)input->value : 0x80;
}

static void drive_effect(void *object, unsigned axis, int effect, float force)
{
   model3_t *m          = (model3_t*)object;
   const input_t *input = drive_axis(m, axis);
   if (input)
      inputs_effect(m->inputs, input, effect, force);
}

static void drive_digit(void *object, unsigned index, UINT8 data)
{
   model3_t *m = (model3_t*)object;
   if (m->outputs && index < 5)
      m->outputs->values[OUTPUT_BILLBOARD1 + index] = data;
}


/******************************************************************************
 Initialization and Reset
******************************************************************************/

/* Connects or disconnects the network board as the settings have it */
static void attach_net_board(model3_t *m)
{
   net_board_init(&m->net_board, m->net_ram, m->net_buffer, m->game.name, m->game.parent,
         m->game.netboard_present && config_get_bool(m->config, "Network", false),
         config_get_unsigned(m->config, "NetworkCabinets", 0));
   m->run_net_board = m->stepping != 0x10 && m->net_board.attached;
}

void model3_reset(model3_t *m)
{
   /* The backup RAM stays what it is */
   memset(m->ram, 0, RAM_SIZE);
   set_crom_bank(m, 0xFF);

   m->security_ptr        = 0;
   m->security_first_read = true;
   m->input_bank          = 0;
   m->serial_fifo1        = 0;
   m->serial_fifo2        = 0;
   m->adc_channel         = 0;
   m->midi_control        = 0;
   m->midi_sent           = 0;
   m->gun_reg             = 0;
   m->output_register[0]  = 0;
   m->output_register[1]  = 0;

   ppc_reset();
   irq_reset(&m->irq);
   mpc10x_reset(&m->pci_bridge);
   scsi_reset(&m->scsi);
   eeprom_reset(&m->eeprom);
   tilegen_reset(&m->tilegen);
   real3d_reset(&m->gpu);
   sound_board_reset(&m->sound_board);
   jtag_reset(&m->jtag);
   if (drive_board_attached(&m->drive_board))
   {
      drive_board_configure(&m->drive_board, config_get_bool(m->config, "ForceFeedback", false),
            config_get_unsigned(m->config, "ForceFeedbackStrength", 5));
      drive_board_reset(&m->drive_board);
   }
   crypto_reset(&m->crypto);
   attach_net_board(m);

   m->gpus_ready = false;
   memset(&m->timings, 0, sizeof(m->timings));

   /* The clock of the emulated machine advances with its frames */
   rtc_set_frame_rate(&m->rtc, config_get_float(m->config, "RefreshRate", 0.0f));
}

/* A region that is there twice if it takes up no more than half of the space */
static size_t load_mirrored(rom_set_t *roms, const char *region, UINT8 *data, size_t capacity,
      void (*swap)(uint8_t *data, size_t size))
{
   size_t size;
   if (!rom_set_read_region(roms, region, data, capacity))
      return ~(size_t)0;
   size = rom_set_region_size(roms, region);
   if (size > capacity)
      size = capacity;
   if (swap)
      swap(data, size);
   if (size <= capacity / 2)
      memcpy(data + capacity / 2, data, size);
   return size;
}

/*
 * Reads the ROMs, the ones of the PowerPC and the 68K as little endian words.
 * Smaller ones are mirrored:
 *
 *  - VROM: 64MB. If <= 32MB, mirror to high 32MB.
 *  - Banked CROM: 128MB. If <= 64MB, mirror to high 64MB.
 *  - Fixed CROM: 8MB. If < 8MB, loaded only in high part of space and low
 *    part is a mirror of (banked) CROM0.
 *  - Sample ROM: 16MB. If <= 8MB, mirror to high 8MB.
 */
static bool load_roms(model3_t *m, rom_set_t *roms)
{
   const size_t failed = ~(size_t)0;
   const size_t size   = rom_set_region_size(roms, "crom");
   UINT8 *crom         = m->crom + CROM_SIZE - size;

   if (size > CROM_SIZE || (size & 3))
   {
      ErrorLog("ROM region 'crom' is not of words or larger than 8 MB.");
      return false;
   }
   if (     load_mirrored(roms, "vrom", m->vrom, VROM_SIZE, NULL) == failed
         || load_mirrored(roms, "banked_crom", m->crom + CROM_SIZE, BANKED_CROM_SIZE, byte_swap32) == failed
         || load_mirrored(roms, "sound_samples", m->sample_rom, SAMPLE_ROM_SIZE, byte_swap16) == failed
         || !rom_set_read_region(roms, "crom", crom, size)
         || !rom_set_read_region(roms, "sound_program", m->sound_rom, SOUND_ROM_SIZE)
         || !rom_set_read_region(roms, "mpeg_program", m->dsb_rom, DSB_ROM_SIZE)
         || !rom_set_read_region(roms, "mpeg_music", m->mpeg_rom, MPEG_ROM_SIZE)
         || !rom_set_read_region(roms, "driveboard_program", m->drive_rom, DRIVE_ROM_SIZE))
      return false;

   byte_swap32(crom, size);
   memcpy(m->crom, m->crom + CROM_SIZE, CROM_SIZE - size);
   byte_swap16(m->sound_rom, SOUND_ROM_SIZE);
   return true;
}

/* The memories and the devices that do not depend on the game */
static bool init_devices(model3_t *m)
{
   UINT8 *memory = (UINT8*)calloc(1, MEMORY_SIZE);

   if (!memory)
   {
      ErrorLog("Insufficient memory for the Model 3 (needs %d MB).", MEMORY_SIZE / MB);
      return false;
   }
   m->memory       = memory;
   m->ram          = memory;
   m->crom         = m->ram + RAM_SIZE;          /* the banked ones come right after */
   m->vrom         = m->crom + CROM_SIZE + BANKED_CROM_SIZE;
   m->backup_ram   = m->vrom + VROM_SIZE;
   m->security_ram = m->backup_ram + BACKUP_RAM_SIZE;
   m->sound_rom    = m->security_ram + SECURITY_RAM_SIZE;
   m->sample_rom   = m->sound_rom + SOUND_ROM_SIZE;
   m->dsb_rom      = m->sample_rom + SAMPLE_ROM_SIZE;
   m->mpeg_rom     = m->dsb_rom + DSB_ROM_SIZE;
   m->drive_rom    = m->mpeg_rom + MPEG_ROM_SIZE;
   m->net_buffer   = m->drive_rom + DRIVE_ROM_SIZE;
   m->net_ram      = m->net_buffer + NET_BUFFER_SIZE;
   set_crom_bank(m, 0xFF);

   bus_init(&m->bus, m);
   m->bus.read8   = model3_read8;
   m->bus.read16  = model3_read16;
   m->bus.read32  = model3_read32;
   m->bus.read64  = model3_read64;
   m->bus.write8  = model3_write8;
   m->bus.write16 = model3_write16;
   m->bus.write32 = model3_write32;
   m->bus.write64 = model3_write64;
   irq_reset(&m->irq);
   pci_bus_init(&m->pci_bus);
   mpc10x_init(&m->pci_bridge, &m->pci_bus);
   /* The interrupts of the SCSI controller and of the Real3D's DMA can't be masked,
    * so their bit is outside of the 8 there are */
   scsi_init(&m->scsi, &m->bus, &m->irq, 0x100);
   rtc_init(&m->rtc);
   eeprom_init(&m->eeprom);
   jtag_init(&m->jtag, &m->gpu, real3d_write_jtag_modeword);
   if (     !tilegen_init(&m->tilegen, &m->irq)
         || !real3d_init(&m->gpu, m->vrom, &m->bus, &m->irq, 0x100, m->gpu_multi_threaded))
      return false;
   if (!sound_board_init(&m->sound_board, m->sound_rom, m->sample_rom,
            config_get_float(m->config, "Balance", 0.0f),
            config_get_float(m->config, "BalanceLeftRight", 0.0f),
            config_get_float(m->config, "BalanceFrontRear", 0.0f)))
   {
      ErrorLog("Insufficient memory for the sound board.");
      return false;
   }

   pci_bus_attach(&m->pci_bus, 13, &m->gpu, real3d_read_pci_config_space, real3d_write_pci_config_space);
   pci_bus_attach(&m->pci_bus, 14, &m->scsi, scsi_pci_read, scsi_pci_write);
   pci_bus_attach(&m->pci_bus, 16, m, read_pci_config, write_pci_config);
   return true;
}

/* The CPU and the PCI bridge are those of the board, whatever frequency is set */
static bool init_cpu(model3_t *m)
{
   PPC_CONFIG config;
   PPC_FETCH_REGION *regions = m->fetch_regions;

   config.bus_frequency = BUS_FREQUENCY_66MHZ;
   switch (m->stepping)
   {
      case 0x20:
      case 0x21:
         config.pvr                      = PPC_MODEL_603R;   /* 166 MHz */
         config.bus_frequency_multiplier = 0x25;             /* 2.5 */
         mpc10x_set_model(&m->pci_bridge, 0x106);
         break;
      case 0x15:
         config.pvr                      = PPC_MODEL_603E;   /* 100 MHz */
         config.bus_frequency_multiplier = 0x15;             /* 1.5 */
         mpc10x_set_model(&m->pci_bridge, 0x105);
         break;
      case 0x10:
         config.pvr                      = PPC_MODEL_603R;   /* 66 MHz */
         config.bus_frequency_multiplier = 0x10;             /* 1 */
         mpc10x_set_model(&m->pci_bridge, 0x105);
         break;
      default:
         ErrorLog("Cannot configure Model 3 because game uses unrecognized stepping (%s).",
               m->game.stepping);
         return false;
   }

   ppc_init(&config);
   ppc_attach_bus(&m->bus);
   ppc_set_ram_ptr(m->ram);
   regions[0].start = 0;
   regions[0].end   = RAM_SIZE - 1;
   regions[0].ptr   = (UINT32*)m->ram;
   regions[1].start = 0xFF800000;
   regions[1].end   = 0xFFFFFFFF;
   regions[1].ptr   = (UINT32*)m->crom;
   regions[2].start = 0;
   regions[2].end   = 0;
   regions[2].ptr   = NULL;
   ppc_set_fetch(regions);
   return true;
}

/* The boards a game has or not */
static bool init_boards(model3_t *m, const rom_set_t *roms)
{
   const game_t *game = &m->game;
   drive_board_host_t host;
   int drive_board;

   if (rom_set_region_size(roms, "mpeg_program"))
   {
      const bool type2 = !strcmp(game->mpeg_board, "DSB2");
      if (type2 || !strcmp(game->mpeg_board, "DSB1"))
      {
         if (type2)
            byte_swap16(m->dsb_rom, DSB_ROM_SIZE);   /* the program is the 68K's */
         m->dsb = dsb_create(type2 ? DSB_TYPE_2 : DSB_TYPE_1, m->dsb_rom, m->mpeg_rom,
               config_get_bool(m->config, "EmulateDSB", false));
         if (!m->dsb)
         {
            ErrorLog("Insufficient memory for the Digital Sound Board.");
            return false;
         }
      }
      else if (!*game->mpeg_board)
         ErrorLog("No MPEG board type defined in game XML for MPEG ROMs.");
      else
         ErrorLog("Unknown MPEG board type '%s'. Only 'DSB1' and 'DSB2' are supported.",
               game->mpeg_board);
   }
   m->sound_board.dsb       = m->dsb;
   /* Games with swapped channels have them swapped back */
   m->sound_board.flip_game = game->audio == GAME_AUDIO_STEREO_RL
      || game->audio == GAME_AUDIO_QUAD_1_FRL_2_RRL || game->audio == GAME_AUDIO_QUAD_1_RRL_2_FRL;

   /* The ski board is simulated and has no program. Any other without one is not there. */
   host.object   = m;
   host.position = drive_position;
   host.effect   = drive_effect;
   host.digit    = drive_digit;
   drive_board   = game->drive_board == DRIVE_BOARD_TYPE_SKI || rom_set_region_size(roms, "driveboard_program")
         ? game->drive_board : DRIVE_BOARD_TYPE_NONE;
   if (drive_board == DRIVE_BOARD_TYPE_WHEEL && encoding_crc32(0, m->drive_rom, DRIVE_ROM_SIZE) == DRIVE_BOARD_DIRECT_CRC)
      drive_board = DRIVE_BOARD_TYPE_DIRECT_WHEEL;
   if (!drive_board_init(&m->drive_board, drive_board, m->drive_rom, &host))
      return false;

   crypto_init(&m->crypto, game->encryption_key, m, read_security_ram);
   return true;
}

static void log_game(const model3_t *m)
{
   const game_t *game = &m->game;
   InfoLog("Title:          %s%s%s%s", game->title, *game->version ? " (" : "",
         game->version, *game->version ? ")" : "");
   InfoLog("ROM Set:        %s", game->name);
   InfoLog("Developer:      %s", game->manufacturer);
   InfoLog("Year:           %u", game->year);
   InfoLog("Stepping:       %s", game->stepping);
   if (m->dsb)
      InfoLog("Extra Hardware: Digital Sound Board (Type %s)", game->mpeg_board);
   if (drive_board_attached(&m->drive_board))
      InfoLog("Extra Hardware: %s", m->drive_board.type == DRIVE_BOARD_TYPE_BILLBOARD
            ? "Billboard" : "Drive Board");
   if (game->encryption_key)
      InfoLog("Extra Hardware: Security Board");
   if (game->netboard_present)
      InfoLog("Extra Hardware: Net Board");
}

bool model3_load(model3_t *m, const game_t *game, rom_set_t *roms)
{
   const char *name     = game->name;
   const char *stepping = game->stepping;

   m->game     = *game;
   m->stepping = strlen(stepping) == 3 && stepping[1] == '.'
      ? ((stepping[0] - '0') << 4) | (stepping[2] - '0') : 0;

   /* Some games have their controls wired in a way of their own */
   m->fishing_upright = !strcmp(name, "getbassur");
   m->fishing_deluxe  = !strcmp(name, "bassdx") || !strcmp(name, "getbassdx") || !strcmp(name, "getbass");
   m->guns_paired     = !strcmp(name, "lostwsga") || !strcmp(name, "lostwsgo");

   if (!init_devices(m) || !load_roms(m, roms) || !init_cpu(m) || !init_boards(m, roms))
      return false;
   real3d_set_stepping(&m->gpu, m->stepping);
   jtag_set_stepping(&m->jtag, m->stepping);
   attach_net_board(m);
   log_game(m);
   return true;
}

void model3_detach_renderers(model3_t *m)
{
   m->render2d = NULL;
   m->super_aa = NULL;
   memset(&m->gpu.renderer, 0, sizeof(m->gpu.renderer));
}

void model3_attach_renderers(model3_t *m, render2d_t *render2d,
      const real3d_renderer_t *render3d, super_aa_t *super_aa)
{
   m->render2d = render2d;
   m->super_aa = super_aa;
   render2d_attach_draw_buffers(render2d, m->tilegen.shown[0], m->tilegen.shown[1]);
   real3d_attach_renderer(&m->gpu, render3d);
}

model3_t *model3_create(const config_t *config)
{
   model3_t *m = (model3_t*)calloc(1, sizeof(*m));
   if (!m)
      return NULL;
   m->config              = config;
   m->multi_threaded      = config_get_bool(config, "MultiThreaded", false);
   m->gpu_multi_threaded  = config_get_bool(config, "GPUMultiThreaded", false);
   m->security_first_read = true;
   return m;
}

#define BMP_HEADER_SIZE 54     /* of form_bmp_header() */

/* What a texel of the sheet is */
enum picture_format
{
   PICTURE_RGBA8 = 0,
   PICTURE_T1RGB5_OPAQUE,  /* format 0 without its transparency */
   PICTURE_T1RGB5,         /* TRRR RRGG GGGB BBBB, T is transparent */
   PICTURE_A4L4_LOW,       /* xxxx xxxx AAAA LLLL */
   PICTURE_L4A4_LOW,       /* xxxx xxxx LLLL AAAA */
   PICTURE_A4L4_HIGH,      /* AAAA LLLL xxxx xxxx */
   PICTURE_L4A4_HIGH,      /* LLLL AAAA xxxx xxxx */
   PICTURE_L8_LOW,         /* xxxx xxxx LLLL LLLL, 0xFF is transparent */
   PICTURE_L8_HIGH,        /* LLLL LLLL xxxx xxxx */
   PICTURE_RGBA4,          /* RRRR GGGG BBBB AAAA */
   PICTURE_L4_0,           /* xxxx xxxx xxxx LLLL, 0xF is transparent */
   PICTURE_L4_1,           /* xxxx xxxx LLLL xxxx */
   PICTURE_L4_2,           /* xxxx LLLL xxxx xxxx */
   PICTURE_L4_3            /* LLLL xxxx xxxx xxxx */
};

/* 4 and 5 bits as 8 */
#define EXPAND4(x) ((uint8_t)(((x) & 0xF) * 17))
#define EXPAND5(x) ((uint8_t)(((x) & 0x1F) * 255 / 31))

static void convert_pixel(uint8_t *bgra, enum picture_format format, unsigned pixel)
{
   uint8_t light = 0;
   uint8_t alpha = 0xFF;

   switch (format)
   {
      case PICTURE_T1RGB5:
         if (pixel & 0x8000)
            alpha = 0;
         /* fall-through */
      case PICTURE_T1RGB5_OPAQUE:
         bgra[0] = EXPAND5(pixel);
         bgra[1] = EXPAND5(pixel >> 5);
         bgra[2] = EXPAND5(pixel >> 10);
         bgra[3] = alpha;
         return;
      case PICTURE_RGBA4:
         bgra[0] = EXPAND4(pixel >> 4);
         bgra[1] = EXPAND4(pixel >> 8);
         bgra[2] = EXPAND4(pixel >> 12);
         bgra[3] = EXPAND4(pixel);
         return;
      case PICTURE_A4L4_HIGH:
         pixel >>= 8;
         /* fall-through */
      case PICTURE_A4L4_LOW:
         light = EXPAND4(pixel);
         alpha = EXPAND4(pixel >> 4);
         break;
      case PICTURE_L4A4_HIGH:
         pixel >>= 8;
         /* fall-through */
      case PICTURE_L4A4_LOW:
         light = EXPAND4(pixel >> 4);
         alpha = EXPAND4(pixel);
         break;
      case PICTURE_L8_HIGH:
         pixel >>= 8;
         /* fall-through */
      case PICTURE_L8_LOW:
         light = (uint8_t)pixel;
         alpha = light == 0xFF ? 0 : 0xFF;
         break;
      default:
         light = EXPAND4(pixel >> ((format - PICTURE_L4_0) * 4));
         alpha = light == 0xFF ? 0 : 0xFF;
         break;
   }
   bgra[0] = light;
   bgra[1] = light;
   bgra[2] = light;
   bgra[3] = alpha;
}

/* The texture sheet as pictures, in every format it is read in */
static void dump_textures(const real3d_t *gpu)
{
   static const struct
   {
      const char      *path;
      enum picture_format format;
   } pictures[] = {
      { "textures_t1rgb5_contour.bmp", PICTURE_T1RGB5 },
      { "textures_t1rgb5_opaque.bmp",  PICTURE_T1RGB5_OPAQUE },
      { "textures_a4l4_lo.bmp",        PICTURE_A4L4_LOW },
      { "textures_l4a4_lo.bmp",        PICTURE_L4A4_LOW },
      { "textures_a4l4_hi.bmp",        PICTURE_A4L4_HIGH },
      { "textures_l4a4_hi.bmp",        PICTURE_L4A4_HIGH },
      { "textures_l8_lo.bmp",          PICTURE_L8_LOW },
      { "textures_l8_hi.bmp",          PICTURE_L8_HIGH },
      { "textures_rgba4.bmp",          PICTURE_RGBA4 },
      { "textures_l4_0.bmp",           PICTURE_L4_0 },
      { "textures_l4_1.bmp",           PICTURE_L4_1 },
      { "textures_l4_2.bmp",           PICTURE_L4_2 },
      { "textures_l4_3.bmp",           PICTURE_L4_3 }
   };
   const size_t size = BMP_HEADER_SIZE + 2048 * 2048 * 4;
   uint8_t *file     = (uint8_t*)malloc(size);
   unsigned i;

   if (!file)
      return;
   form_bmp_header(file, 2048, 2048, true);
   for (i = 0; i < sizeof(pictures) / sizeof(pictures[0]); i++)
   {
      uint8_t *bgra = file + BMP_HEADER_SIZE;
      unsigned y;
      /* The lowest row is the first */
      for (y = 2048; y--; )
      {
         const uint16_t *pixels = &gpu->texture_ram[y * 2048];
         unsigned x;
         for (x = 0; x < 2048; x++, bgra += 4)
            convert_pixel(bgra, pictures[i].format, pixels[x]);
      }
      if (filestream_write_file(pictures[i].path, file, (int64_t)size))
         InfoLog("Wrote the textures to '%s'.", pictures[i].path);
      else
         ErrorLog("Unable to write '%s'.", pictures[i].path);
   }
   free(file);
}

void model3_free(model3_t *m)
{
   if (!m)
      return;
   model3_wait(m);
   board_thread_stop(&m->main_thread);
   board_thread_stop(&m->sound_thread);
   board_thread_stop(&m->drive_thread);

   if (m->gpu.texture_ram && config_get_bool(m->config, "DumpTextures", false))
      dump_textures(&m->gpu);
   net_packet_connect(NULL, NULL, 1);
   net_link_connect(NULL, NULL);
   free(m->dsb);
   free(m->sound_board.memory_pool);
   drive_board_free(&m->drive_board);
   tilegen_free(&m->tilegen);
   real3d_free(&m->gpu);
   free(m->memory);
   free(m);
}
