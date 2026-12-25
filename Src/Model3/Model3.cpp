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
 * Model3.cpp
 *
 * Implementation of the CModel3 class: a complete Model 3 machine.
 *
 * To-Do List
 * ----------
 *  - Save state format has changed slightly. No longer need dmaUnknownRegister
 *    in Real3D.cpp and security board-related variable was added to Model 3
 *    state. PowerPC timing variables have changed. Before 0.3a release,
 *    important to change format version #.
 *  - Remove FLIPENDIAN32() macros and have little endian devices flip data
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
 * For further information, see ReadInputs().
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

#include "Model3.h"

#include <new>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "Supermodel.h"
#include "Game.h"
#include "Util/BMPFile.h"
#include "Network/net_board.h"
#include "OSD/libretro/net_link.h"
#include "OSD/libretro/net_packet.h"
#include <features/features_cpu.h>
#include "OSD/Video.h"
#include "Util/ByteSwap.h"
#include <functional>
#include <algorithm>


// Libretro core options
#include "OSD/libretro/CoreOptionsTypes.h"
extern CoreOptions g_options;
/******************************************************************************
 Model 3 Inputs

 Game controls. The EEPROM is mapped here as well.
******************************************************************************/

UINT8 CModel3::ReadInputs(unsigned reg)
{
  UINT8 adc[8];
  UINT8 data;
  reg &= 0x3F;
  switch (reg)
  {
  case 0x00:  // input bank
    return inputBank;

  case 0x04:  // current input bank

    data = 0xFF;

    if ((inputBank&1) == 0)
    {
      data &= ~(Inputs->coin[0].value);        // Coin 1
      data &= ~(Inputs->coin[1].value<<1);     // Coin 2
      data &= ~(Inputs->test[0].value<<2);     // Test A
      data &= ~(Inputs->service[0].value<<3);  // Service A
      data &= ~(Inputs->start[0].value<<4);    // Start 1
      data &= ~(Inputs->start[1].value<<5);    // Start 2
    }
    else
    {
      data &= ~(Inputs->service[1].value<<6);  // Service B
      data &= ~(Inputs->test[1].value<<7);     // Test B
      data = (data&0xDF)|(eeprom_read(&EEPROM)<<5);    // bank 1 contains EEPROM data bit
    }

    if ((m_game.inputs & GAME_INPUT_SKI))
    {
      if ((inputBank&1) == 0)
      {
        data &= ~(Inputs->ski_poll_left.value<<5);
        data &= ~(Inputs->ski_select1.value<<6);
        data &= ~(Inputs->ski_select2.value<<7);
        data &= ~(Inputs->ski_select3.value<<4);
      }
    }

    return data;

  case 0x08:  // game-specific inputs

    data = 0xFF;

    if ((m_game.inputs & GAME_INPUT_SKI))
    {
      data &= ~(Inputs->ski_poll_right.value<<0);
    }

    if ((m_game.inputs & GAME_INPUT_JOYSTICK1))
    {
      data &= ~(Inputs->up[0].value<<5);     // P1 Up
      data &= ~(Inputs->down[0].value<<4);   // P1 Down
      data &= ~(Inputs->left[0].value<<7);   // P1 Left
      data &= ~(Inputs->right[0].value<<6);  // P1 Right
    }

    if ((m_game.inputs & GAME_INPUT_FIGHTING))
    {
      data &= ~(Inputs->escape[0].value<<3); // P1 Escape
      data &= ~(Inputs->guard[0].value<<2);  // P1 Guard
      data &= ~(Inputs->kick[0].value<<1);   // P1 Kick
      data &= ~(Inputs->punch[0].value<<0);  // P1 Punch
    }

    if ((m_game.inputs & GAME_INPUT_SPIKEOUT))
    {
      data &= ~(Inputs->shift.value<<2);     // Shift
      data &= ~(Inputs->beat.value<<0);      // Beat
      data &= ~(Inputs->charge.value<<1);    // Charge
      data &= ~(Inputs->jump.value<<3);      // Jump
    }

    if ((m_game.inputs & GAME_INPUT_SOCCER))
    {
      data &= ~(Inputs->short_pass[0].value<<2);  // P1 Short Pass
      data &= ~(Inputs->long_pass[0].value<<0);   // P1 Long Pass
      data &= ~(Inputs->shoot[0].value<<1);      // P1 Shoot
    }

    if ((m_game.inputs & GAME_INPUT_VR4))
    {
      data &= ~(Inputs->vr[0].value<<0); // VR1 Red
      data &= ~(Inputs->vr[1].value<<1); // VR2 Blue
      data &= ~(Inputs->vr[2].value<<2); // VR3 Yellow
      data &= ~(Inputs->vr[3].value<<3); // VR4 Green
    }

    if ((m_game.inputs & GAME_INPUT_VIEWCHANGE))
    {
      // Harley is wired slightly differently
      if ((m_game.inputs & GAME_INPUT_HARLEY))
        data &= ~(Inputs->view_change.value<<1);  // View change
      else
        data &= ~(Inputs->view_change.value<<0);  // View change
    }

    if ((m_game.inputs & GAME_INPUT_SHIFT4))
    {
      if (Inputs->gear_shift4.value == 2)       // Shift 2
        data &= ~0x60;
      else if (Inputs->gear_shift4.value == 4)  // Shift 4
        data &= ~0x20;
      if (Inputs->gear_shift4.value == 1)       // Shift 1
        data &= ~0x50;
      else if (Inputs->gear_shift4.value == 3)  // Shift 3
        data &= ~0x10;
    }

    if ((m_game.inputs & GAME_INPUT_SHIFTUPDOWN))
    {
      // Harley is wired slightly differently
      if ((m_game.inputs & GAME_INPUT_HARLEY))
      {
        if (Inputs->gear_shift_up.value)         // Shift up
          data &= ~0x20;
        else if (Inputs->gear_shift_down.value)  // Shift down
          data &= ~0x10;
      }
      else
      {
        if (Inputs->gear_shift_up.value)         // Shift up
          data &= ~0x50;
        else if (Inputs->gear_shift_down.value)  // Shift down
          data &= ~0x60;
      }
    }

    if ((m_game.inputs & GAME_INPUT_HANDBRAKE))
      data &= ~(Inputs->hand_brake.value<<1);   // Hand brake

    if ((m_game.inputs & GAME_INPUT_HARLEY))
      data &= ~(Inputs->music_select.value<<0); // Music select

    if ((m_game.inputs & GAME_INPUT_GUN1))
      data &= ~(Inputs->trigger[0].value<<0);  // P1 Trigger

    if ((m_game.inputs & GAME_INPUT_ANALOG_JOYSTICK))
    {
      data &= ~(Inputs->analog_joy_trigger1.value<<5); // Trigger 1
      data &= ~(Inputs->analog_joy_trigger2.value<<4); // Trigger 2
      data &= ~(Inputs->analog_joy_event1.value<<0);   // Event Button 1
      data &= ~(Inputs->analog_joy_event2.value<<1);   // Event Button 2
    }

    if ((m_game.inputs & GAME_INPUT_TWIN_JOYSTICKS)) // First twin joystick
    {
      /*
       * Process left joystick inputs first
       */

      // Shot trigger and Turbo
      data &= ~(Inputs->twin_joy_shot1.value<<0);
      data &= ~(Inputs->twin_joy_turbo1.value<<1);

      // Stick
      data &= ~(Inputs->twin_joy_left1.value<<7);
      data &= ~(Inputs->twin_joy_right1.value<<6);
      data &= ~(Inputs->twin_joy_up1.value<<5);
      data &= ~(Inputs->twin_joy_down1.value<<4);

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
      if (Inputs->twin_joy_turn_left.value)
        data &= ~0x10;
      else if (Inputs->twin_joy_turn_right.value)
        data &= ~0x20;
      else if (Inputs->twin_joy_forward.value)
        data &= ~0x20;
      else if (Inputs->twin_joy_reverse.value)
        data &= ~0x10;

      /*
       * Strafe/crouch/jump are mutually exclusive.
       *
       * Strafe Left:   1L 2L
       * Strafe Right:  1R 2R
       * Jump:          1L 2R
       * Crouch:        1R 2L
       */
      if (Inputs->twin_joy_strafe_left.value)
        data &= ~0x80;
      else if (Inputs->twin_joy_strafe_right.value)
        data &= ~0x40;
      else if (Inputs->twin_joy_jump.value)
        data &= ~0x80;
      else if (Inputs->twin_joy_crouch.value)
        data &= ~0x40;
    }

    if ((m_game.inputs & GAME_INPUT_ANALOG_GUN1))
    {
      data &= ~(Inputs->analog_trigger_left[0].value<<0);
      data &= ~(Inputs->analog_trigger_right[0].value<<1);
    }

    if ((m_game.inputs & GAME_INPUT_MAGTRUCK))
      data &= ~(Inputs->magical_pedal1.value << 0);

    if ((m_game.inputs & GAME_INPUT_FISHING))
    {
      if (!strcmp(m_game.name, "getbassur"))
      {
        // bass fishing
        data &= ~(Inputs->fishing_cast.value << 0);
        data &= ~(Inputs->fishing_select.value << 1);
      }
      else
      {
        // get bass fishing
        data &= ~(!Inputs->fishing_cast.value << 4);
        data &= ~(!Inputs->fishing_select.value << 5);
      }
    }
    return data;

  case 0x10: // Drive board
      return OutputRegister[0];
  case 0x14: // Lamps
      return OutputRegister[1];

  case 0x0C:  // game-specific inputs

    data = 0xFF;

    if (drive_board_attached(&DriveBoard) && DriveBoard.type != DRIVE_BOARD_TYPE_BILLBOARD)
    {
      // If driveboard is set as billboard, don't read BillBoard reg (no inputs)
      data = drive_board_read(&DriveBoard);
    }

    if ((m_game.inputs & GAME_INPUT_JOYSTICK2))
    {
      data &= ~(Inputs->up[1].value<<5);     // P2 Up
      data &= ~(Inputs->down[1].value<<4);   // P2 Down
      data &= ~(Inputs->left[1].value<<7);   // P2 Left
      data &= ~(Inputs->right[1].value<<6);  // P2 Right
    }

    if ((m_game.inputs & GAME_INPUT_FIGHTING))
    {
      data &= ~(Inputs->escape[1].value<<3); // P2 Escape
      data &= ~(Inputs->guard[1].value<<2);  // P2 Guard
      data &= ~(Inputs->kick[1].value<<1);   // P2 Kick
      data &= ~(Inputs->punch[1].value<<0);  // P2 Punch
    }

    if ((m_game.inputs & GAME_INPUT_SOCCER))
    {
      data &= ~(Inputs->short_pass[1].value<<2);  // P2 Short Pass
      data &= ~(Inputs->long_pass[1].value<<0);   // P2 Long Pass
      data &= ~(Inputs->shoot[1].value<<1);      // P2 Shoot
    }

    if ((m_game.inputs & GAME_INPUT_TWIN_JOYSTICKS)) // Second twin joystick (see register 0x08 for comments)
    {

      data &= ~(Inputs->twin_joy_shot2.value<<0);
      data &= ~(Inputs->twin_joy_turbo2.value<<1);

      data &= ~(Inputs->twin_joy_left2.value<<7);
      data &= ~(Inputs->twin_joy_right2.value<<6);
      data &= ~(Inputs->twin_joy_up2.value<<5);
      data &= ~(Inputs->twin_joy_down2.value<<4);

      if (Inputs->twin_joy_turn_left.value)
        data &= ~0x20;
      else if (Inputs->twin_joy_turn_right.value)
        data &= ~0x10;
      else if (Inputs->twin_joy_forward.value)
        data &= ~0x20;
      else if (Inputs->twin_joy_reverse.value)
        data &= ~0x10;

      if (Inputs->twin_joy_strafe_left.value)
        data &= ~0x80;
      else if (Inputs->twin_joy_strafe_right.value)
        data &= ~0x40;
      else if (Inputs->twin_joy_jump.value)
        data &= ~0x40;
      else if (Inputs->twin_joy_crouch.value)
        data &= ~0x80;
    }

    if ((m_game.inputs & GAME_INPUT_GUN2))
      data &= ~(Inputs->trigger[1].value<<0);  // P2 Trigger

    if ((m_game.inputs & GAME_INPUT_ANALOG_GUN2))
    {
      data &= ~(Inputs->analog_trigger_left[1].value<<0);
      data &= ~(Inputs->analog_trigger_right[1].value<<1);
    }

    if ((m_game.inputs & GAME_INPUT_MAGTRUCK))
      data &= ~(Inputs->magical_pedal2.value << 0);

    return data;

  case 0x18:         // swtrilgy and getbass. Remove IO board error on getbass. Not sure, but may be related to device feedback ?
      data = 0x7f;   // Note : when this returned value is wrong, there is a side effect on Ocean Hunter game, a sort of 3d interlaced effect
      if (!strcmp(m_game.name, "bassdx") || !strcmp(m_game.name, "getbassdx") || !strcmp(m_game.name, "getbass"))  // Prevent I/O erreur after a while (related to tension)
      {
          data = 0x01;
      }
      return data;

  case 0x2C:  // Serial FIFO 1
    return serialFIFO1;

  case 0x30:  // Serial FIFO 2
    return serialFIFO2;

  case 0x34:  // Serial FIFO full/empty flags
    if (m_game.inputs & (GAME_INPUT_GUN1 | GAME_INPUT_GUN2)) {
      return 0x0C;
    }
    else {
      return 0;
    }

  case 0x3C:  // ADC

    // Load ADC channels with input data
    memset(adc, 0, sizeof(adc));
    if ((m_game.inputs & GAME_INPUT_VEHICLE))
    {
      adc[0] = (UINT8)Inputs->steering.value;
      adc[1] = (UINT8)Inputs->accelerator.value;
      adc[2] = (UINT8)Inputs->brake.value;
      if ((m_game.inputs & GAME_INPUT_HARLEY))
        adc[3] = (UINT8)Inputs->rear_brake.value;
    }

    if ((m_game.inputs & GAME_INPUT_ANALOG_JOYSTICK))
    {
      adc[0] = (UINT8)Inputs->analog_joy_y.value;
      adc[1] = (UINT8)Inputs->analog_joy_x.value;
    }

    if (m_game.inputs & (GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2))
    {
      adc[0] = (UINT8)Inputs->analog_gun_x[0].value;
      adc[2] = (UINT8)Inputs->analog_gun_y[0].value;
      adc[1] = (UINT8)Inputs->analog_gun_x[1].value;
      adc[3] = (UINT8)Inputs->analog_gun_y[1].value;

  	  // Unclear why this is necessary or how to cleanly fix it, so I'm
  	  // disabling it but leaving it here for future reference. The proper fix is
  	  // probably to allow users to define inverted controls for this game only,
  	  // which means the input system must support loading per-game config (not
  	  // all analog_gun games require axis inversion to be playable).
	  if (!strcmp(m_game.name, "lostwsga") || !strcmp(m_game.name, "lostwsgo"))
	  { // to do, not a string compare
        adc[0] =       (UINT8)Inputs->analog_gun_x[0].value; // order is different for some reason in lost world
        adc[1] = 255 - (UINT8)Inputs->analog_gun_y[0].value; // why are values inverted? is this the wrong place to fix this
        adc[2] =       (UINT8)Inputs->analog_gun_x[1].value;
        adc[3] = 255 - (UINT8)Inputs->analog_gun_y[1].value;
      }
    }

    if ((m_game.inputs & GAME_INPUT_SKI))
    {
      adc[0] = (UINT8)Inputs->ski_y.value;
      adc[1] = (UINT8)Inputs->ski_x.value;
    }

    if ((m_game.inputs & GAME_INPUT_MAGTRUCK))
    {
      adc[0] = uint8_t(Inputs->magical_lever1.value);
      adc[1] = uint8_t(Inputs->magical_lever2.value);
    }

    if ((m_game.inputs & GAME_INPUT_FISHING))
    {
      adc[0] = uint8_t(Inputs->fishing_rod_y.value);
      adc[1] = uint8_t(Inputs->fishing_rod_x.value);
      adc[2] = uint8_t(Inputs->fishing_tension.value); // get bass fishing only : Tension Sensor ?
      adc[3] = uint8_t(Inputs->fishing_reel.value);
      adc[5] = uint8_t(Inputs->fishing_stick_x.value);
      adc[4] = uint8_t(Inputs->fishing_stick_y.value);
    }

    // Read out appropriate channel
    data = adc[adcChannel&7];
    ++adcChannel;
    return data;

  default:
    break;
  }

  return 0xFF;  // controls are active low
}

void CModel3::WriteInputs(unsigned reg, UINT8 data)
{
  switch (reg&0x3F)
  {
  case 0:
    eeprom_write(&EEPROM, (data>>6)&1,(data>>7)&1,(data>>5)&1);
    inputBank = data;
    break;

  case 0x10:  // Drive board
    if (drive_board_attached(&DriveBoard))
      drive_board_write(&DriveBoard, data);
    if (NULL != Outputs) // TODO - check gameInputs
      Outputs->values[OUTPUT_RAW_DRIVE] = data;
    OutputRegister[0] = data;
    break;

  case 0x14:  // Lamp outputs (Daytona/Scud Race/Sega Rally/Le Mans 24)
    if (NULL != Outputs) // TODO - check gameInputs
    {
      Outputs->values[OUTPUT_LAMP_START] = !!(data&0x04);
      Outputs->values[OUTPUT_LAMP_VIEW1] = !!(data&0x08);
      Outputs->values[OUTPUT_LAMP_VIEW2] = !!(data&0x10);
      Outputs->values[OUTPUT_LAMP_VIEW3] = !!(data&0x20);
      Outputs->values[OUTPUT_LAMP_VIEW4] = !!(data&0x40);
      Outputs->values[OUTPUT_LAMP_LEADER] = !!(data&0x80);
      Outputs->values[OUTPUT_RAW_LAMPS] = data;
    }
    OutputRegister[1] = data;
    break;

  case 0x24:  // Serial FIFO 1
    switch (data) // Command
    {
    case 0x00:    // Light gun register select
      gunReg = serialFIFO2;
      break;
    case 0x87:    // Read light gun register
      serialFIFO1 = 0;  // clear serial FIFO 1
      serialFIFO2 = 0;
      if ((m_game.inputs & GAME_INPUT_GUN1)||(m_game.inputs & GAME_INPUT_GUN2))
      {
        switch (gunReg)
        {
        case 0: // Player 1 gun Y (low 8 bits)
          serialFIFO2 = Inputs->gun_y[0].value&0xFF;
          break;
        case 1: // Player 1 gun Y (high 2 bits)
          serialFIFO2 = (Inputs->gun_y[0].value>>8)&3;
          break;
        case 2: // Player 1 gun X (low 8 bits)
          serialFIFO2 = Inputs->gun_x[0].value&0xFF;
          break;
        case 3: // Player 1 gun X (high 2 bits)
          serialFIFO2 = (Inputs->gun_x[0].value>>8)&3;
          break;
        case 4: // Player 2 gun Y (low 8 bits)
          serialFIFO2 = Inputs->gun_y[1].value&0xFF;
          break;
        case 5: // Player 2 gun Y (high 2 bits)
          serialFIFO2 = (Inputs->gun_y[1].value>>8)&3;
          break;
        case 6: // Player 2 gun X (low 8 bits)
          serialFIFO2 = Inputs->gun_x[1].value&0xFF;
          break;
        case 7: // Player 2 gun X (high 2 bits)
          serialFIFO2 = (Inputs->gun_x[1].value>>8)&3;
          break;
        case 8: // Off-screen indicator (bit 0 = player 1, bit 1 = player 2, set indicates off screen)
          serialFIFO2 = (Inputs->trigger_offscreen[1]<<1)|Inputs->trigger_offscreen[0];
          break;
        default:
          DebugLog("Unknown gun register: %X\n", gunReg);
          break;
        }
      }
      break;
    default:
      DebugLog("Uknown command to serial FIFO: %02X\n", data);
      break;
    }
    break;
  case 0x28:  // Serial FIFO 2
    serialFIFO2 = data;
    break;
  case 0x3C:
    adcChannel = data&7;
    break;
  default:
    break;
  }
  //printf("Controls: %X=%02X\n", reg, data);
}


/******************************************************************************
 Model 3 Security Device

 The security device is present in some games. Virtual On and Dirt Devils read
 tile pattern data from it. Spikeout calls a routine at PC=0x6FAC8 that writes/
 reads the security device and, if the return value in R3 is 0, prints "ILLEGAL
 ROM" and locks the game. Our habit of returning all 1's for unknown reads
 seems to help avoid this.
******************************************************************************/

UINT16 CModel3::ReadSecurityRAM(void *object, UINT32 addr)
{
  if (addr < 0x8000)
    return (*(UINT32 *) &((CModel3 *)object)->securityRAM[addr * 4]) >> 16;
  return 0;
}

UINT32 CModel3::ReadSecurity(unsigned reg)
{
  switch (reg)
  {
  case 0x00:  // Status
    return 0;
  case 0x1C:  // Data
    if (m_securityFirstRead)
    {
      m_securityFirstRead = false;
      return 0xFFFF0000;
    }
    else
    {
      return crypto_decrypt(&m_cryptoDevice) << 16;
    }
  default:
    DebugLog("Security read: reg=%X\n", reg);
    break;
  }

  return 0xFFFFFFFF;
}

void CModel3::WriteSecurity(unsigned reg, UINT32 data)
{
  switch (reg)
  {
  case 0x10:
  case 0x14:
    crypto_set_address_low(&m_cryptoDevice, 0);
    crypto_set_address_high(&m_cryptoDevice, 0);
    m_securityFirstRead = true;
    break;
  case 0x18:
  {
    uint16_t subKey = data >> 16;
    subKey = ((subKey & 0xFF00) >> 8) | ((subKey & 0x00FF) << 8);
    crypto_set_subkey(&m_cryptoDevice, subKey);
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

UINT32 CModel3::ReadPCIConfigSpace(void * /* object */, unsigned device, unsigned reg, unsigned bits, unsigned /* offset */)
{
  if ((bits==8) || (bits==16))
  {
    DebugLog("Model 3: %d-bit PCI read request for reg=%02X\n", bits, reg);
    return 0;
  }

  switch (device)
  {
  case 16:  // Used by Daytona 2
    switch (reg)
    {
    case 0: // PCI vendor and device ID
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

void CModel3::WritePCIConfigSpace(void * /* object */, unsigned device, unsigned reg, unsigned bits, unsigned /* offset */, UINT32 data)
{
  DebugLog("Model 3: PCI %d-bit write request for device=%d, reg=%02X, data=%08X\n", bits, device, reg, data);
}


/******************************************************************************
 Model 3 System Registers

 NOTE: Different modules that generate IRQs, like the tilegen, Real3D, and
 SCSP, should each call irq_assert(&IRQ, ) on their own.
******************************************************************************/

// Set the CROM bank index (active low logic)
void CModel3::SetCROMBank(unsigned idx)
{
  cromBankReg = idx;
  idx = (~idx) & 0xF;
  cromBank = &crom[0x800000 + (idx*0x800000)];
  DebugLog("CROM bank setting: %d (%02X), PC=%08X, LR=%08X\n", idx, cromBankReg, ppc_get_pc(), ppc_get_lr());
}

UINT8 CModel3::ReadSystemRegister(unsigned reg) const
{
  switch (reg&0x3F)
  {
  case 0x08:  // CROM bank
    return cromBankReg;
  case 0x14:  // IRQ enable
    return irq_read_enable(&IRQ);
  case 0x18:  // IRQ pending
    return irq_read_state(&IRQ);
  case 0x1C:  // unknown (apparently expects some or all bits set)
    //DebugLog("System register %02X read\n", reg);
    return 0xFF;
  case 0x10:  // JTAG Test Access Port
    return jtag_read(&m_jtag) << 5;
  default:
    //DebugLog("System register %02X read\n", reg);
    break;
  }

  return 0xFF;
}

void CModel3::WriteSystemRegister(unsigned reg, UINT8 data)
{
  switch (reg&0x3F)
  {
  case 0x08:  // CROM bank
    SetCROMBank(data);
    break;
  case 0x14:  // IRQ enable
    irq_write_enable(&IRQ, data);
    DebugLog("IRQ ENABLE=%02X\n", data);
    break;
  case 0x18:  // IRQ acknowledge
    irq_deassert(&IRQ, data);
    DebugLog("IRQ ACK? %02X=%02X\n", reg, data);
    break;
  case 0x0C:  // JTAG Test Access Port
  {
    uint8_t tck = (data >> 6) & 1;
    uint8_t tms = (data >> 2) & 1;
    uint8_t tdi = (data >> 5) & 1;
    uint8_t trst = (data >> 7) & 1; // not sure about this one (trst not required to exist by JTAG spec)
    jtag_write(&m_jtag, tck, tms, tdi, trst);
    break;
  }
  case 0x0D:
  case 0x0E:
  case 0x0F:
  case 0x1C:  // LED control
    break;
  default:
    //DebugLog("System register %02X=%02X\n", reg, data);
    break;
  }
}


/******************************************************************************
 Address Space Access Handlers

 NOTE: Testing of some of the address ranges is not strict enough, especially
 for the MPC10x. Write32() handles the MPC10x most correctly.
******************************************************************************/

/*
 * CModel3::Read8(addr):
 * CModel3::Read16(addr):
 * CModel3::Read32(addr):
 * CModel3::Read64(addr):
 *
 * Read handlers.
 */
UINT8 CModel3::Read8(UINT32 addr)
{
  // RAM (most frequently accessed)
  if (addr<0x00800000)
    return ram[addr^3];

  // Other
  switch ((addr >> 24))
  {
  // CROM
  case 0xFF:
    if (addr < 0xFF800000)
      return cromBank[(addr & 0x7FFFFF) ^ 3];
    else
      return crom[(addr & 0x7FFFFF) ^ 3];

  // Real3D DMA
  case 0xC2:
    return real3d_read_dma_register8(&GPU, addr & 0xFF);

  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr >> 16) & 0xFF)
    {
    // Inputs
    case 0x04:
      return ReadInputs(addr & 0x3F);

    // Sound Board
    case 0x08:
      switch (addr & 0xf)
      {
      case 0x0:         // MIDI data port
        return 0x00;    // Something to do with region locked in magtruck (0=locked, 1=unlocked). /!\ no effect if rom patch is activated!
      case 0x4:         // MIDI control port
        return 0x83;    // magtruck country check
      default:
        return 0;
      }
      break;

    // System registers
    case 0x10:
      return ReadSystemRegister(addr & 0x3F);

    // RTC
    case 0x14:
      if ((addr & 3) == 1)  // battery voltage test
        return 0x03;
      else if ((addr & 3) == 0)
        return rtc_read(&RTC, (addr >> 2) & 0xF);
      return 0;

    // Unknown
    default:
      //printf("CMODEL3 : unknown R8 mirror : %x\n", addr >> 16);
      break;
    }

    break;

  // Tile generator
  case 0xF1:
    if (addr < 0xF1120000)
    {
      // Tile generator accesses its RAM as little endian, no adjustment needed here
      return tilegen_read_ram8(&TileGen, addr & 0x1FFFFF);
    }
    break;

  // 53C810 SCSI
  case 0xC0:  // only on Step 1.x
  if (m_runNetBoard)
  {
    switch ((addr & 0x3ffff) >> 16)
    {
    case 0:
      return NetBoard.external[(addr & 0xFFFF) ^ 2];

    case 1: // ioreg 32bits access in 16bits environment
      if (addr > 0xc00101ff)
      {
        printf("R8 ATTENTION OUT OF RANGE\n");
        ErrorLog("Network board read is out of range");
      }
      return (UINT8)net_board_read_register(&NetBoard, (addr & 0x1FF) / 2);

    case 2:
    case 3:
      return netRAM[((addr & 0x1FFFF) / 2)];

    default:
      printf("R8 ATTENTION OUT OF RANGE\n");
      ErrorLog("Network board read is out of range");
      break;
    }
  }
  else if (m_stepping > 0x15 || SCSI.base_address != 0xC0) break;
  case 0xF9:
  case 0xC1:
    return scsi_read(&SCSI, addr&0xFF);

  // Unknown
  default:
    DebugLog("CMODEL3 : unknown R8 : %x\n", addr >> 24);
    break;
  }

  DebugLog("PC=%08X\tread8 : %08X\n", ppc_get_pc(), addr);
  return 0xFF;
}

UINT16 CModel3::Read16(UINT32 addr)
{
  UINT16  data;

  if ((addr&1))
  {
    data =  Read8(addr+0)<<8;
    data |= Read8(addr+1);
    return data;
  }

  // RAM (most frequently accessed)
  if (addr<0x00800000)
    return *(UINT16 *) &ram[addr^2];

  // Other
  switch ((addr>>24))
  {
  // CROM
  case 0xFF:
    if (addr < 0xFF800000)
      return *(UINT16 *) &cromBank[(addr&0x7FFFFF)^2];
    else
      return *(UINT16 *) &crom[(addr&0x7FFFFF)^2];

  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr>>16)&0xFF)
    {
    // Backup RAM
    case 0x0C:
    case 0x0D:
      return *(UINT16 *) &backupRAM[(addr&0x1FFFF)^2];

    // Sound Board
    case 0x08:
      //printf("PPC: Read16 %08X\n", addr);
      break;

    // MPC105
    case 0xC0:  // F0C00CF8
      if (PCIBridge.model == 0x105)
        return mpc10x_read_data(&PCIBridge, 16,addr&3);
      break;

    // MPC106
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
      if (PCIBridge.model == 0x106)
        return mpc10x_read_data(&PCIBridge, 16,addr&3);
      break;

    // Unknown
    default:
      //printf("CMODEL3 : unknown R16 mirror : %x\n", addr >> 16);
      break;
    }

    break;

  // Tile generator
  case 0xF1:
    if (addr < 0xF1120000)
    {
      // Tile generator accesses its RAM as little endian, no adjustment needed here
      data = tilegen_read_ram16(&TileGen, addr&0x1FFFFF);
      return FLIPENDIAN16(data);
    }
    break;

  case 0xc0: // spikeout calls this
  // interesting : poking @4 master to same value as slave (0x100) or simply !=0 -> connected and go in game, but freeze (prints comm error) as soon as players appear after the gate
  // sort of sync ack ? who writes this 16b value ?
  {
    UINT16 result;
    switch ((addr & 0x3ffff) >> 16)
    {
    case 0:
      result = *(UINT16 *)&NetBoard.external[(addr & 0xFFFF) ^ 2];
      return FLIPENDIAN16(result); // result
    default:
      DebugLog("CMODEL3 : unknown R16 : %x (C0)\n", addr);
      break;
    }
  }
  break;
  // Unknown
  default:
    DebugLog("CMODEL3 : unknown R16 : %x (%x)\n", addr, addr >> 24);
    ErrorLog("Network board received an unknown 16-bit read");
    break;
  }

  DebugLog("PC=%08X\tread16: %08X\n", ppc_get_pc(), addr);
  return 0xFFFF;
}

UINT32 CModel3::Read32(UINT32 addr)
{
  UINT32  data;

  if ((addr&3))
  {
    data =  Read16(addr+0)<<16;
    data |= Read16(addr+2);
    return data;
  }

  // RAM (most frequently accessed)
  if (addr < 0x00800000)
    return *(UINT32 *) &ram[addr];

  // Other
  switch ((addr>>24))
  {
  // CROM
  case 0xFF:
    if (addr < 0xFF800000)
      return *(UINT32 *) &cromBank[(addr&0x7FFFFF)];
    else
      return *(UINT32 *) &crom[(addr&0x7FFFFF)];

  // Real3D registers
  case 0x84:
    data = real3d_read_register(&GPU, addr&0x3F);
    return FLIPENDIAN32(data);

  // Real3D DMA
  case 0xC2:
    data = real3d_read_dma_register32(&GPU, addr&0xFF);
    return FLIPENDIAN32(data);

  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr>>16)&0xFF)
    {
    // Inputs
    case 0x04:
      data =  ReadInputs((addr&0x3F)+0) << 24;
      data |= ReadInputs((addr&0x3F)+1) << 16;
      data |= ReadInputs((addr&0x3F)+2) << 8;
      data |= ReadInputs((addr&0x3F)+3) << 0;
      return data;

    // Sound Board
    case 0x08:
      //printf("PPC: Read32 %08X\n", addr);
      break;

    // Backup RAM
    case 0x0C:
    case 0x0D:
      return *(UINT32 *) &backupRAM[(addr&0x1FFFF)];

    // System registers
    case 0x10:
      data =  ReadSystemRegister((addr&0x3F)+0) << 24;
      data |= ReadSystemRegister((addr&0x3F)+1) << 16;
      data |= ReadSystemRegister((addr&0x3F)+2) << 8;
      data |= ReadSystemRegister((addr&0x3F)+3) << 0;
      return data;

    // MPC105
    case 0xC0:  // F0C00CF8
      if (PCIBridge.model == 0x105)
        return mpc10x_read_data(&PCIBridge, 32,0);
      break;

    // MPC106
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
      if (PCIBridge.model == 0x106)
        return mpc10x_read_data(&PCIBridge, 32,0);
      break;

    // RTC
    case 0x14:
      data = (rtc_read(&RTC, (addr>>2)&0xF) << 24);
      data |= 0x00030000; // set these bits to pass battery voltage test
      return data;

    // Security board RAM
    case 0x18:
    case 0x19:
      return *(UINT32 *) &securityRAM[(addr&0x1FFFF)];  // so far, only 32-bit access observed, so we use little endian access

    // Security board registers
    case 0x1A:
      return ReadSecurity(addr&0x3F);

    // Unknown
    default:
      //printf("CModel 3 unknown R32 mirror %x", (addr >> 16) & 0xFF);
      break;
    }

    break;

  // Tile generator
  case 0xF1:
    // Tile generator accesses its RAM as little endian, must flip for big endian PowerPC
    if (addr < 0xF1120000)
    {
      data = tilegen_read_ram32(&TileGen, addr&0x1FFFFF);
      return FLIPENDIAN32(data);
    }
    else if ((addr>=0xF1180000) && (addr<0xF1180100))
    {
      data = tilegen_read_register(&TileGen, addr & 0xFF);
      return FLIPENDIAN32(data);
    }

    break;

  // 53C810 SCSI
  case 0xC0:  // only on Step 1.x
    if (m_runNetBoard)
    {
      UINT32 result;

      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
        result = *(UINT32 *)&NetBoard.external[addr & 0xFFFF];
        result = FLIPENDIAN32(result);
        return ((result << 16) | (result >> 16));

      case 1: // ioreg 32bits access to 16bits range
        if (addr > 0xc00101ff)
        {
          printf("R32 ATTENTION OUT OF RANGE\n");
        }

        result = net_board_read_register(&NetBoard, (addr & 0x1FF) / 2);
        return FLIPENDIAN32(result);

      case 2:
      case 3:
        result = (*(UINT32 *)&netRAM[((addr & 0x1FFFF) / 2)]) & 0x0000ffff;
        return FLIPENDIAN32(result); // result

      default:
        printf("R32 ATTENTION OUT OF RANGE\n");
        break;
      }

    }
    else if (m_stepping > 0x15 || SCSI.base_address != 0xC0) break;
  case 0xF9:
  case 0xC1:
    data =  (scsi_read(&SCSI, (addr+0)&0xFF) << 24);
    data |= (scsi_read(&SCSI, (addr+1)&0xFF) << 16);
    data |= (scsi_read(&SCSI, (addr+2)&0xFF) << 8);
    data |= (scsi_read(&SCSI, (addr+3)&0xFF) << 0);
    return data;

  // Unknown
  default:
    DebugLog("CMODEL3 : unknown R32 : %x\n", addr >> 24);
    break;
  }

  DebugLog("PC=%08X\tread32: %08X\n", ppc_get_pc(), addr);
  return 0xFFFFFFFF;
}

UINT64 CModel3::Read64(UINT32 addr)
{
  UINT64  data;

  data = Read32(addr+0);
  data <<= 32;
  data |= Read32(addr+4);
  //printf("read64 %x = %x\n",addr,data);
  return data;
}

/*
 * CModel3::Write8(addr, data):
 * CModel3::Write16(addr, data):
 * CModel3::Write32(addr, data):
 * CModel3::Write64(addr, data):
 *
 * Write handlers.
 */
void CModel3::Write8(UINT32 addr, UINT8 data)
{
  // RAM (most frequently accessed)
  if (addr < 0x00800000)
  {
    ram[addr^3] = data;
    return;
  }

  // Other
  switch ((addr>>24))
  {
  // Real3D DMA
  case 0xC2:
    real3d_write_dma_register8(&GPU, addr&0xFF,data);
    break;

  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr>>16)&0xFF)
    {
    // Inputs
    case 0x04:
      WriteInputs(addr&0x3F,data);
      break;

    // Sound Board
    case 0x08:
      //printf("PPC: %08X=%02X * (PC=%08X, LR=%08X)\n", addr, data, ppc_get_pc(), ppc_get_lr());
      if ((addr & 0xF) == 0)      // MIDI data port
      {
        sound_board_write_midi(&SoundBoard, data);
        irq_deassert(&IRQ, 0x40);
      }
      else if ((addr & 0xF) == 4) // MIDI control port
      {
        midiCtrlPort = data;
        if ((data & 0x20) == 0)
          irq_deassert(&IRQ, 0x40);
      }
      break;

    // Backup RAM
    case 0x0C:
    case 0x0D:
      backupRAM[(addr&0x1FFFF)^3] = data;
      break;

    // System registers
    case 0x10:
      WriteSystemRegister(addr&0x3F,data);
      break;

    // RTC (writes are not emulated)
    case 0x14:
      break;

    // Unknown
    default:
      //printf("CMODEL3 : unknown W8 mirror : %x\n", addr >> 16);
      break;
    }

    DebugLog("PC=%08X\twrite8 : %08X=%02X\n", ppc_get_pc(), addr, data);
    break;

  // Tile generator
  case 0xF1:
    if (addr < 0xF1120000)
    {
      // Tile generator accesses its RAM as little endian, no adjustment needed here
      tilegen_write_ram8(&TileGen, addr&0x1FFFFF, data);
      break;
    }
    goto Unknown8;

  // MPC105
  case 0xF8:
    if (PCIBridge.model == 0x105)
      mpc10x_write_register(&PCIBridge, addr&0xFF,data);
    break;

  // 53C810 SCSI
  case 0xC0:  // only on Step 1.x
    if (m_runNetBoard)
    {
      //printf("CModel 3 : write8 %x<-%x\n", addr, data);

      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
        NetBoard.external[(addr & 0xFFFF) ^ 2] = data;
        break;

      case 1: // ioreg 32bits access to 16bits range
        if (addr > 0xc00101ff)
        {
          printf("W8 ATTENTION OUT OF RANGE\n");
        }

        net_board_write_register(&NetBoard, (addr & 0x1FF) / 2, data);
        break;

      case 2:
      case 3:
        *(UINT8 *)&netRAM[(addr & 0x1FFFF)/2] = data;
        break;

      default:
        printf("W8 ATTENTION OUT OF RANGE\n");
        break;
      }

      break;
    }
    else if (m_stepping > 0x15 || SCSI.base_address != 0xC0) break;
  case 0xF9:
  case 0xC1:
    scsi_write(&SCSI, addr&0xFF,data);
    break;

  // Unknown:
  default:
  Unknown8:
    //printf("CMODEL3 : unknown W8 : %x\n", addr >> 24); // harleyb unknown 0xF1
    DebugLog("PC=%08X\twrite8 : %08X=%02X\n", ppc_get_pc(), addr, data);
    break;
  }
}

void CModel3::Write16(UINT32 addr, UINT16 data)
{
  if ((addr&1))
  {
    Write8(addr+0,data>>8);
    Write8(addr+1,data&0xFF);
    return;
  }

  // RAM (most frequently accessed)
  if (addr < 0x00800000)
  {
    *(UINT16 *) &ram[addr^2] = data;
    return;
  }

  // Other
  switch ((addr>>24))
  {
  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr>>16)&0xFF)
    {
    // Sound Board
    case 0x08:
      //printf("%08X=%04X\n", addr, data);
      break;

    // Backup RAM
    case 0x0C:
    case 0x0D:
      *(UINT16 *) &backupRAM[(addr&0x1FFFF)^2] = data;
      break;

    // MPC105
    case 0xC0:  // F0C00CF8
      if (PCIBridge.model == 0x105)
        mpc10x_write_data(&PCIBridge, 16,addr&2,data);
      break;

    // Unknown
    default:
      //printf("CMODEL3 : unknown W16 mirror : %x\n", addr >> 16);
      break;
    }

    DebugLog("PC=%08X\twrite16 : %08X=%04X\n", ppc_get_pc(), addr, data);
    break;

  // Tile generator
  case 0xF1:
    if (addr < 0xF1120000)
    {
      // Tile generator accesses its RAM as little endian, no adjustment needed here
      tilegen_write_ram16(&TileGen, addr&0x1FFFFF, FLIPENDIAN16(data));
    }
    goto Unknown16;

  // MPC105
  case 0xF8:
    if (PCIBridge.model == 0x105)
    {
      // Write in big endian order, like a real PowerPC
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+0,data>>8);
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+1,data&0xFF);
    }
    break;

  case 0xC0: // skichamp only
    //printf("CModel 3 : write16 %x<-%x\n", addr, data);


    switch ((addr & 0x3ffff) >> 16)
    {
    case 0:
      *(UINT16 *)&NetBoard.external[(addr & 0xFFFF) ^ 2] = FLIPENDIAN16(data);
      break;

    default:
      //printf("CMODEL3 : unknown W16 : %x\n", addr >> 24);
      break;
    }

    break;

  // Unknown
  default:
  Unknown16:
    DebugLog("PC=%08X\twrite16: %08X=%04X\n", ppc_get_pc(), addr, data);
    break;
  }
}

void CModel3::Write32(UINT32 addr, UINT32 data)
{
  if ((addr&3))
  {
    Write16(addr+0,data>>16);
    Write16(addr+2,data);
    return;
  }

  // RAM (most frequently accessed)
  if (addr<0x00800000)
  {
    *(UINT32 *) &ram[addr] = data;
    return;
  }

  // Other
  switch ((addr>>24))
  {
  // Real3D trigger
  case 0x88:  // 88000000
    real3d_flush(&GPU);
    break;

  // Real3D low culling RAM
  case 0x8C:  // 8C000000-8C400000
    real3d_write_low_culling_ram(&GPU, addr&0x3FFFFF,FLIPENDIAN32(data));
    break;

  // Real3D high culling RAM
  case 0x8E:  // 8E000000-8E100000
    real3d_write_high_culling_ram(&GPU, addr&0xFFFFF,FLIPENDIAN32(data));
    break;

  // Real3D texture port
  case 0x90:  // 90000000-90??????
    real3d_write_texture_port(&GPU, addr&0xFF,FLIPENDIAN32(data));
    break;

  // Real3D texture FIFO
  case 0x94:  // 94000000-94100000
    real3d_write_texture_fifo(&GPU, FLIPENDIAN32(data));
    break;

  // Real3D polygon RAM
  case 0x98:  // 98000000-98400000
    real3d_write_polygon_ram(&GPU, addr&0x3FFFFF,FLIPENDIAN32(data));
    break;

  // Real3D configuration registers
  case 0x9C:  // 9Cxxxxxx
    real3d_write_configuration_register(&GPU, addr, FLIPENDIAN32(data));
    break;

  // Real3D DMA
  case 0xC2:  // C2000000-C2000100
    real3d_write_dma_register32(&GPU, addr&0xFF,FLIPENDIAN32(data));
    break;

  // Various
  case 0xF0:
  case 0xFE:  // mirror

    switch ((addr>>16)&0xFF)
    {
    // Inputs
    case 0x04:
      WriteInputs((addr&0x3F)+0,(data>>24)&0xFF);
      WriteInputs((addr&0x3F)+1,(data>>16)&0xFF);
      WriteInputs((addr&0x3F)+2,(data>>8)&0xFF);
      WriteInputs((addr&0x3F)+3,(data>>0)&0xFF);
      break;

    // Sound Board
    case 0x08:
      //printf("PPC: %08X=%08X\n", addr, data);
      break;

    // Backup RAM
    case 0x0C:
    case 0x0D:
      *(UINT32 *) &backupRAM[(addr&0x1FFFF)] = data;
      break;

    // MPC105
    case 0x80:  // F0800CF8
      if (PCIBridge.model == 0x105)
        mpc10x_write_address(&PCIBridge, data);
      break;

    // MPC105/106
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
      if ((PCIBridge.model == 0x105) && (addr>=0xF0C00CF8) && (addr<0xF0C00D00))    // MPC105
        mpc10x_write_data(&PCIBridge, 32,0,data);
      else if ((PCIBridge.model == 0x106) && (addr>=0xFEC00000) && (addr<0xFEE00000)) // MPC106
        mpc10x_write_address(&PCIBridge, data);
      else if ((PCIBridge.model == 0x106) && (addr>=0xFEE00000) && (addr<0xFEF00000)) // MPC106
        mpc10x_write_data(&PCIBridge, 32,0,data);
      break;

    // System registers
    case 0x10:
      WriteSystemRegister((addr&0x3F)+0,(data>>24)&0xFF);
      WriteSystemRegister((addr&0x3F)+1,(data>>16)&0xFF);
      WriteSystemRegister((addr&0x3F)+2,(data>>8)&0xFF);
      WriteSystemRegister((addr&0x3F)+3,(data>>0)&0xFF);
      break;

    // RTC (writes are not emulated)
    case 0x14:
      break;

    // Security board RAM
    case 0x18:
    case 0x19:
      *(UINT32 *) &securityRAM[(addr&0x1FFFF)] = data;
      break;

    // Security board registers
    case 0x1A:
      WriteSecurity(addr&0x3F,data);
      break;

    // Unknown
    default:
      //printf("CMODEL3 : unknown W32 mirror : %x\n", addr >> 16);
      break;
    }

    DebugLog("PC=%08X\twrite32: %08X=%08X\n", ppc_get_pc(), addr, data);
    break;

  // Tile generator
  case 0xF1:
    if (addr < 0xF1120000)
    {
      // Tile generator accesses its RAM as little endian, must flip for big endian PowerPC
      data = FLIPENDIAN32(data);
      tilegen_write_ram32(&TileGen, addr&0x1FFFFF,data);
      break;
    }
    else if ((addr>=0xF1180000) && (addr<0xF1180100))
    {
      tilegen_write_register(&TileGen, addr&0xFF,FLIPENDIAN32(data));
      if (addr == 0xf118000c) {
        real3d_tilegen_draw_frame(&GPU, FLIPENDIAN32(data));
      }
      break;
    }

    goto Unknown32;

  // MPC105
  case 0xF8:  // F8FFF000-F8FFF0FF
    if (PCIBridge.model == 0x105)
    {
      // Write in big endian order, like a real PowerPC
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+0,(data>>24)&0xFF);
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+1,(data>>16)&0xFF);
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+2,(data>>8)&0xFF);
      mpc10x_write_register(&PCIBridge, (addr&0xFF)+3,data&0xFF);
    }
    break;

  // 53C810 SCSI
  case 0xC0:  // step 1.x only
    if (m_runNetBoard)
    {
      UINT32 temp;
      switch ((addr & 0x3ffff) >> 16)
      {
      case 0:
        temp = FLIPENDIAN32(data);
        *(UINT32 *)&NetBoard.external[addr & 0xFFFF] = (temp << 16) | (temp >> 16);
        break;

      case 1: // ioreg 32bits access to 16bits range
        if (addr > 0xc00101ff)
        {
          printf("W32 ATTENTION OUT OF RANGE\n");
        }

        net_board_write_register(&NetBoard, (addr & 0x1FF) / 2, FLIPENDIAN16(data >> 16));
        break;

      case 2:
      case 3:
        *(UINT16 *)&netRAM[((addr & 0x1FFFF) / 2)] = FLIPENDIAN16(data >> 16);
        break;

      default:
        printf("W32 ATTENTION OUT OF RANGE\n");
        break;
      }

      break;
    }
    else if (m_stepping > 0x15 || SCSI.base_address != 0xC0) break;
  case 0xF9:
  case 0xC1:
    scsi_write(&SCSI, (addr&0xFF)+0,(data>>24)&0xFF);
    scsi_write(&SCSI, (addr&0xFF)+1,(data>>16)&0xFF);
    scsi_write(&SCSI, (addr&0xFF)+2,(data>>8)&0xFF);
    scsi_write(&SCSI, (addr&0xFF)+3,data&0xFF);
    break;

  // Unknown
  default:
  Unknown32:
      if (m_runNetBoard) DebugLog("CMODEL3 : unknown W32 : %x (%x) data=%d\n", addr,addr >> 24,data);
    //printf("PC=%08X\twrite32: %08X=%08X\n", ppc_get_pc(), addr, data);
    DebugLog("PC=%08X\twrite32: %08X=%08X\n", ppc_get_pc(), addr, data);
    break;
  }
}

void CModel3::Write64(UINT32 addr, UINT64 data)
{
    //printf("write64 %x <- %x\n", addr, data);
    Write32(addr+0, (UINT32) (data>>32));
    Write32(addr+4, (UINT32) data);
}


/******************************************************************************
 Emulation and Interface Functions
******************************************************************************/

void CModel3::SaveState(blockfile_t *SaveState)
{
  // Write Model 3 state
  blockfile_new_block(SaveState, "Model 3", "Src/Model3/Model3.cpp");
  blockfile_write(SaveState, &inputBank, sizeof(inputBank));
  blockfile_write(SaveState, &serialFIFO1, sizeof(serialFIFO1));
  blockfile_write(SaveState, &serialFIFO2, sizeof(serialFIFO2));
  blockfile_write(SaveState, &gunReg, sizeof(gunReg));
  blockfile_write(SaveState, &adcChannel, sizeof(adcChannel));
  blockfile_write(SaveState, &cromBankReg, sizeof(cromBankReg));
  blockfile_write(SaveState, &securityPtr, sizeof(securityPtr));
  blockfile_write(SaveState, ram, 0x800000);
  blockfile_write(SaveState, backupRAM, 0x20000);
  blockfile_write(SaveState, securityRAM, 0x20000);
  blockfile_write(SaveState, &midiCtrlPort, sizeof(midiCtrlPort));
  int32_t securityFirstRead = m_securityFirstRead;
  blockfile_write(SaveState, &securityFirstRead, sizeof(securityFirstRead));

  // All devices...
  ppc_save_state(SaveState);
  irq_save_state(&IRQ, SaveState);
  mpc10x_save_state(&PCIBridge, SaveState);
  scsi_save_state(&SCSI, SaveState);
  eeprom_save_state(&EEPROM, SaveState);
  tilegen_save_state(&TileGen, SaveState);
  real3d_save_state(&GPU, SaveState);
  sound_board_save_state(&SoundBoard, SaveState);  // also saves DSB state
  drive_board_save_state(&DriveBoard, SaveState);
  crypto_save_state(&m_cryptoDevice, SaveState);
  jtag_save_state(&m_jtag, SaveState);
  rtc_save_state(&RTC, SaveState);
  // Whether it is connected or not, for the size to be the same
  if (m_game.netboard_present && NetBoard.family)
    net_board_save_state(&NetBoard, SaveState);
}

void CModel3::LoadState(blockfile_t *SaveState)
{
  // Load Model 3 state
  if (!blockfile_find_block(SaveState, "Model 3"))
  {
    ErrorLog("Unable to load Model 3 core state. Save state file is corrupt.");
    return;
  }

  blockfile_read(SaveState, &inputBank, sizeof(inputBank));
  blockfile_read(SaveState, &serialFIFO1, sizeof(serialFIFO1));
  blockfile_read(SaveState, &serialFIFO2, sizeof(serialFIFO2));
  blockfile_read(SaveState, &gunReg, sizeof(gunReg));
  blockfile_read(SaveState, &adcChannel, sizeof(adcChannel));
  blockfile_read(SaveState, &cromBankReg, sizeof(cromBankReg));
  SetCROMBank(cromBankReg); // update CROM bank
  blockfile_read(SaveState, &securityPtr, sizeof(securityPtr));
  blockfile_read(SaveState, ram, 0x800000);
  blockfile_read(SaveState, backupRAM, 0x20000);
  blockfile_read(SaveState, securityRAM, 0x20000);
  blockfile_read(SaveState, &midiCtrlPort, sizeof(midiCtrlPort));
  int32_t securityFirstRead;
  blockfile_read(SaveState, &securityFirstRead, sizeof(securityFirstRead));
  m_securityFirstRead = securityFirstRead != 0;

  // All devices...
  real3d_load_state(&GPU, SaveState);
  tilegen_load_state(&TileGen, SaveState);
  if (Render2D)
    render2d_attach_draw_buffers(Render2D, TileGen.shown[0], TileGen.shown[1]);
  eeprom_load_state(&EEPROM, SaveState);
  scsi_load_state(&SCSI, SaveState);
  mpc10x_load_state(&PCIBridge, SaveState);
  irq_load_state(&IRQ, SaveState);
  ppc_load_state(SaveState);
  sound_board_load_state(&SoundBoard, SaveState);
  drive_board_load_state(&DriveBoard, SaveState);
  crypto_load_state(&m_cryptoDevice, SaveState);
  jtag_load_state(&m_jtag, SaveState);
  rtc_load_state(&RTC, SaveState);
  if (m_game.netboard_present && NetBoard.family)
    net_board_load_state(&NetBoard, SaveState);
}

void CModel3::SaveNVRAM(blockfile_t *NVRAM)
{
  // Load EEPROM
  eeprom_save_state(&EEPROM, NVRAM);

  // Save backup RAM
  blockfile_new_block(NVRAM, "Backup RAM", "Src/Model3/Model3.cpp");
  blockfile_write(NVRAM, backupRAM, 0x20000);
}

void CModel3::LoadNVRAM(blockfile_t *NVRAM)
{
  // Load EEPROM
  eeprom_load_state(&EEPROM, NVRAM);

  // Load backup RAM
  if (!blockfile_find_block(NVRAM, "Backup RAM"))
  {
    ErrorLog("Unable to load Model 3 backup RAM. NVRAM file is corrupt.");
    return;
  }
  blockfile_read(NVRAM, backupRAM, 0x20000);
}

void CModel3::ClearNVRAM(void)
{
  memset(backupRAM, 0, 0x20000);
  eeprom_clear(&EEPROM);
}

// Frame timings are counted in CPU cycles, or the closest thing to them, and only for the timing overlay
static UINT64 TimingTicks(void)
{
  return g_options.timing_overlay ? (UINT64)cpu_features_get_perf_counter() : 0;
}

void CModel3::RunFrame(bool skipRender, INT16 *audio, unsigned audioFrames)
{
  UINT64 start = TimingTicks();

  m_audio = audio;
  m_audioFrames = audioFrames;

  // Falls back to a single thread if the board threads cannot be started
  if (m_multiThreaded && StartThreads())
  {
    // Pass skip hint to PPC thread before waking it
    m_skipRender = skipRender;

    // Wake threads for PPC main board (if multi-threading GPU) and drive board (if attached) so they can process a frame
    if (m_gpuMultiThreaded)
      board_thread_post(&m_ppcBoardThread);
    if (drive_board_attached(&DriveBoard))
      board_thread_post(&m_driveBoardThread);

    // If not multi-threading GPU, then run PPC main board for a frame and sync GPUs now in this thread.
    // The sound board runs its frame once the main board has sent it all the commands of its own,
    // as it does without threads: what it plays does not depend on how fast either thread is.
    if (!m_gpuMultiThreaded)
    {
      RunMainBoardFrame(skipRender);
      board_thread_post(&m_soundBoardThread);
      if (!skipRender)
        SyncGPUs();
    }

    // Render frame (skip if frame skipping)
    if (!skipRender)
      RenderFrame();

    // Wait for PPC main board and drive board threads to finish their work (if they are running and haven't finished already)
    board_thread_wait(&m_ppcBoardThread);
    if (m_gpuMultiThreaded)
      board_thread_post(&m_soundBoardThread);
    board_thread_wait(&m_driveBoardThread);

    // If multi-threading GPU, then sync GPUs last (only if rendering this frame)
    if (m_gpuMultiThreaded && !skipRender)
      SyncGPUs();

    net_board_run_frame(&NetBoard);

    // The frame's audio is complete when the frame is
    board_thread_wait(&m_soundBoardThread);
  }
  else
  {
    // If not multi-threaded, then just process and render a single frame for PPC main board, sound board and drive board in turn in this thread
    RunMainBoardFrame(skipRender);
    if (!skipRender)
    {
      SyncGPUs();
      RenderFrame();
    }
    RunSoundBoardFrame();
    if (drive_board_attached(&DriveBoard))
      RunDriveBoardFrame();
    net_board_run_frame(&NetBoard);
  }

  timings.frameTicks = TimingTicks() - start;
  // Frame counter
  timings.frameId++;
}

static unsigned GetCPUClockFrequencyInHz(const game_t &game, const config_t *config)
{
  // Core option overrides config file and stepping defaults
  if (g_options.ppc_frequency > 0)
    return (unsigned)g_options.ppc_frequency * 1000000;

  unsigned mhz = config_get_unsigned(config, "PowerPCFrequency", 0);
  if (!mhz)
  {
    if (!strcmp(game.stepping, "1.0"))
      mhz = 66;
    else if (!strcmp(game.stepping, "1.5"))
      mhz = 100;
    else  // 2.x
      mhz = 166;
  }
  return mhz * 1000000;
}

void CModel3::RunMainBoardFrame(bool skipRender)
{
	UINT64 start = TimingTicks();

  rtc_run_frame(&RTC);

	/* 
   * Compute display timings. Refresh rate is 57.524160 Hz and we assume frame timing is the same as System 24:
   *
   * - 25 scanlines from /VSYNC high to /BLANK high (top border)
   * - 384 scanlines from /BLANK high to /BLANK low (active display)
   * - 11 scanlines from /BLANK low to /VSYNC low (bottom border)
   * - 4 scanlines from /VSYNC low to /VSYNC high (vertical sync. pulse)
	 *
   * 424 lines total: 384 display and 40 blanking/vsync.
	 */ 
	unsigned ppcCycles		= GetCPUClockFrequencyInHz(m_game, &m_config);
	unsigned frameCycles	= (unsigned)((float)ppcCycles / 57.524160f);
	unsigned lineCycles     = frameCycles / 424;
    unsigned vBlankCycles   = lineCycles * 40;

	// Games will start writing a new frame after the ping-pong buffers have been flipped, which is indicated by the
	// ping-pong status bit. The timing of ping-pong flip is determined by the value of tilegen register 0x08, which
	// is the number of active video lines to display before ping-pong flip occurs. Most games set it to 238 or 239
	// so that ping-pong flip occurs 66% of the frame time after IRQ2, though a few games set it to a higher value.

	// Scale PPC timer ratio according to speed at which the PowerPC is being emulated so that the observed running frequency of the PPC timer
	// registers is more or less correct.  This is needed to get the Virtua Striker 2 series of games running at the right speed (they are
	// too slow otherwise).  Other games appear to not be affected by this ratio so much as their running speed depends more on the timing of
	// the Real3D status bit below.
	ppc_set_timer_ratio(ppc_get_bus_freq_multipler() * 2 * ppcCycles / ppc_get_cycles_per_sec());

	// VBlank
	if (gpusReady)
	{
        tilegen_begin_vblank(&TileGen);
		real3d_begin_vblank(&GPU);
        
		// keep running cycles until IRQ2 is acknowledged
		// Ski Champ can hang if we check the MIDI control port too early
		// and miss MIDI interrupts pending before the next IRQ2
		while (irq_read_enable(&IRQ) & 0x2 && irq_read_state(&IRQ) & 0x2 && vBlankCycles > 1000)
		{
			ppc_execute(1000);
            vBlankCycles -= 1000;
		}

		/*
		* Sound:
		*
		* Bit 0x20 of the MIDI control port appears to enable periodic interrupts,
		* which are used to send MIDI commands. Often games will write 0x27, send
		* a series of commands, and write 0x06 to stop. Other games, like Star
		* Wars Trilogy and Sega Rally 2, will enable interrupts at the beginning
		* by writing 0x37 and will disable/enable interrupts to control command
		* output.
		*/
		//printf("\t-- BEGIN (Ctrl=%02X, IRQEn=%02X, IRQPend=%02X) --\n", midiCtrlPort, irq_read_enable(&IRQ)&0x40, irq_read_state(&IRQ));
		int irqCount = 0;
		while ((midiCtrlPort & 0x20))
			//while (midiCtrlPort == 0x27)  // 27 triggers IRQ sequence, 06 stops it
		{
			// Don't waste time firing MIDI interrupts if game has disabled them
			if ((irq_read_enable(&IRQ) & 0x40) == 0)
				break;

			// Process MIDI interrupt
			irq_assert(&IRQ, 0x40);
			ppc_execute(1000); // give PowerPC time to acknowledge IR
            vBlankCycles -= 1000;

			++irqCount;
			if (irqCount > 128)
			{
				break;
			}
		}

        ppc_execute(vBlankCycles);

		irq_assert(&IRQ, 0x0D);

		// End VBlank
		real3d_end_vblank(&GPU);
	}

    auto pingPongFlipLine = tilegen_read_register(&TileGen, 0x08);

	// Run the PowerPC for the active display part of the frame
    for (int i = 0; i < 384; i++)
    {
        if (static_cast<UINT32>(i) == pingPongFlipLine) {
            real3d_flip_ping_pong_bit(&GPU);
        }

        if (i == 383) {
            irq_assert(&IRQ, 0x02);       // irq2 is asserted at the start of the last line on system24 (as apposed to the end). Lost world won't work without this, the game soft locks. We assume the same here
        }

        if (!skipRender)
            tilegen_draw_line(&TileGen, i);
        ppc_execute(lineCycles);
    }

	timings.ppcTicks = TimingTicks() - start;
}

void CModel3::SyncGPUs(void)
{
  UINT64 start = TimingTicks();

  timings.syncSize = real3d_sync_snapshots(&GPU);
  tilegen_sync_snapshots(&TileGen);
  render2d_attach_draw_buffers(Render2D, TileGen.shown[0], TileGen.shown[1]);
  gpusReady = true;

  timings.syncTicks = TimingTicks() - start;
}

void CModel3::RenderFrame(void)
{
  UINT64 start = TimingTicks();

  // Call OSD video callbacks
  if (BeginFrameVideo() && gpusReady)
  {
    // Render frame
    render2d_set_wide_background(Render2D, config_get_bool(&m_config, "WideBackground", false));
    real3d_begin_frame(&GPU);
    render2d_pre_render_frame(Render2D);
    render2d_render_frame_bottom(Render2D);
    real3d_render_frame(&GPU);
    render2d_render_frame_top(Render2D);
    super_aa_draw(m_superAA);
  }

  EndFrameVideo();

  timings.renderTicks = TimingTicks() - start;
}

void CModel3::RunSoundBoardFrame(void)
{
  // Sound emulation is configured when content is loaded. Without it the frame is silent.
  if (!config_get_bool(&m_config, "EmulateSound", false))
  {
    memset(m_audio, 0, m_audioFrames * 2 * sizeof(INT16));
    return;
  }
  UINT64 start = TimingTicks();
  sound_board_run_frame(&SoundBoard, m_audio, m_audioFrames, config_get_int(&m_config, "SoundVolume", 0),
      config_get_int(&m_config, "MusicVolume", 0), config_get_bool(&m_config, "FlipStereo", false));
  m_soundTicks = TimingTicks() - start;
}

void CModel3::RunDriveBoardFrame(void)
{
  UINT64 start = TimingTicks();
  drive_board_run_frame(&DriveBoard);
  timings.drvTicks = TimingTicks() - start;
}

bool CModel3::StartThreads(void)
{
  if (startedThreads)
    return true;

  // Create PPC main board thread if multi-threading GPU, sound board thread, and drive board thread if one is attached
  if ((m_gpuMultiThreaded && !board_thread_start(&m_ppcBoardThread, RunMainBoardThread, this)) ||
      !board_thread_start(&m_soundBoardThread, RunSoundBoardThread, this) ||
      (drive_board_attached(&DriveBoard) && !board_thread_start(&m_driveBoardThread, RunDriveBoardThread, this)))
  {
    ErrorLog("Unable to start the board threads. Switching back to single-threaded mode.\n");
    board_thread_stop(&m_ppcBoardThread);
    board_thread_stop(&m_soundBoardThread);
    board_thread_stop(&m_driveBoardThread);
    m_multiThreaded = false;
    return false;
  }

  startedThreads = true;
  return true;
}

bool CModel3::PauseThreads(void)
{
  if (!startedThreads)
    return true;

  // The boards are done with everything they were given
  board_thread_wait(&m_ppcBoardThread);
  board_thread_wait(&m_soundBoardThread);
  board_thread_wait(&m_driveBoardThread);
  return true;
}

bool CModel3::ResumeThreads(void)
{
  return true;
}

void CModel3::StopThreads(void)
{
  if (!startedThreads)
    return;

  PauseThreads();
  board_thread_stop(&m_ppcBoardThread);
  board_thread_stop(&m_soundBoardThread);
  board_thread_stop(&m_driveBoardThread);
  startedThreads = false;
}

FrameTimings CModel3::GetTimings(void)
{
  FrameTimings t = timings;
  t.sndTicks = m_soundTicks;
  return t;
}

void CModel3::RunMainBoardThread(void *data)
{
  CModel3 *model3 = (CModel3*)data;
  model3->RunMainBoardFrame(model3->m_skipRender);
}

void CModel3::RunSoundBoardThread(void *data)
{
  CModel3 *model3 = (CModel3*)data;
  model3->RunSoundBoardFrame();
}

void CModel3::RunDriveBoardThread(void *data)
{
  CModel3 *model3 = (CModel3*)data;
  model3->RunDriveBoardFrame();
}

void CModel3::Reset(void)
{
  // Clear memory (but do not modify backup RAM!)
  memset(ram, 0, 0x800000);

  // Initial bank is bank 0
  SetCROMBank(0xFF);

  // Reset security device
  securityPtr = 0;
  m_securityFirstRead = true;

  // Reset inputs
  inputBank = 0;
  serialFIFO1 = 0;
  serialFIFO2 = 0;
  adcChannel = 0;

  // MIDI
  midiCtrlPort = 0;

  // Reset all devices
  ppc_reset();
  irq_reset(&IRQ);
  mpc10x_reset(&PCIBridge);
  scsi_reset(&SCSI);
  eeprom_reset(&EEPROM);
  tilegen_reset(&TileGen);
  real3d_reset(&GPU);
  sound_board_reset(&SoundBoard);
  jtag_reset(&m_jtag);

  if (drive_board_attached(&DriveBoard))
  {
    drive_board_configure(&DriveBoard, config_get_bool(&m_config, "ForceFeedback", false),
        config_get_unsigned(&m_config, "ForceFeedbackStrength", 5));
    drive_board_reset(&DriveBoard);
  }

  crypto_reset(&m_cryptoDevice);

  gpusReady = false;

  timings.ppcTicks = 0;
  timings.syncSize = 0;
  timings.syncTicks = 0;
  timings.renderTicks = 0;
  m_soundTicks = 0;
  timings.drvTicks = 0;
  timings.netTicks = 0;
  // Apply frontend board/topology changes with the normal machine reset.
  AttachNetBoard();
  timings.frameTicks = 0;
  timings.frameId = 0;

  // The clock of the emulated machine advances with its frames
  rtc_set_frame_rate(&RTC, config_get_float(&m_config, "RefreshRate", 0.0f));
  
  DebugLog("Model 3 reset\n");
}


/******************************************************************************
 Initialization, Shutdown, and ROM Management
******************************************************************************/

const game_t &CModel3::GetGame() const
{
  return m_game;
}

/*
 * Reads the ROMs, with mirroring as necessary for the following cases:
 *
 *  - VROM: 64MB. If <= 32MB, mirror to high 32MB.
 *  - Banked CROM: 128MB. If <= 64MB, mirror to high 64MB.
 *  - Fixed CROM: 8MB. If < 8MB, loaded only in high part of space and low
 *    part is a mirror of (banked) CROM0.
 *  - Sample ROM: 16MB. If <= 8MB, mirror to high 8MB.
 */
bool CModel3::LoadROMs(rom_set_t *roms)
{
  static const size_t MB = 0x100000;
  const struct
  {
    const char *region;
    UINT8 *data;
    size_t capacity;
    bool mirrored;
  } regions[] = {
    { "vrom",               vrom,           64*MB,    true },
    { "banked_crom",        &crom[8*MB],    128*MB,   true },
    { "sound_samples",      sampleROM,      16*MB,    true },
    { "sound_program",      soundROM,       512*1024, false },
    { "mpeg_program",       dsbROM,         128*1024, false },
    { "mpeg_music",         mpegROM,        16*MB,    false },
    { "driveboard_program", driveROM,       64*1024,  false }
  };
  const size_t cromSize = rom_set_region_size(roms, "crom");

  for (const auto &region: regions)
  {
    const size_t half = region.capacity / 2;
    size_t size;
    if (!rom_set_read_region(roms, region.region, region.data, region.capacity))
      return false;
    size = rom_set_region_size(roms, region.region);
    if (region.mirrored && size && size <= half)
      memcpy(region.data + half, region.data, size);
  }

  if (cromSize > 8*MB)
  {
    ErrorLog("ROM region 'crom' is larger than 8 MB.");
    return false;
  }
  if (!rom_set_read_region(roms, "crom", &crom[8*MB - cromSize], cromSize))
    return false;
  memcpy(crom, &crom[8*MB], 8*MB - cromSize);

  // Convert PowerPC and 68K ROMs to little endian words
  byte_swap32(crom, 8*MB + 128*MB);
  byte_swap16(soundROM, 512*1024);
  byte_swap16(sampleROM, 16*MB);
  return true;
}

// Stepping-dependent parameters (MPC10x type, etc.) are initialized here
Result CModel3::LoadGame(const game_t &game, rom_set_t *rom_set)
{
  memset(&m_game, 0, sizeof(m_game));
  if (!LoadROMs(rom_set))
    return Result::FAIL;

  // Configure CPU and PCI bridge
  PPC_CONFIG  ppc_config;

  // CPU model, bus timing and PCI bridge are properties of the emulated board
  // and therefore remain stepping-dependent. A PowerPC frequency override only
  // changes the per-frame cycle budget in GetCPUClockFrequencyInHz(), matching
  // standalone Supermodel.
  if (!strcmp(game.stepping, "2.0") || !strcmp(game.stepping, "2.1"))
  {
    ppc_config.pvr = PPC_MODEL_603R;  // 166 MHz
    ppc_config.bus_frequency = BUS_FREQUENCY_66MHZ;
    ppc_config.bus_frequency_multiplier = 0x25; // 2.5X multiplier
    mpc10x_set_model(&PCIBridge, 0x106);        // MPC106
  }
  else if (!strcmp(game.stepping, "1.5"))
  {
    ppc_config.pvr = PPC_MODEL_603E;  // 100 MHz
    ppc_config.bus_frequency = BUS_FREQUENCY_66MHZ;
    ppc_config.bus_frequency_multiplier = 0x15; // 1.5X multiplier
    mpc10x_set_model(&PCIBridge, 0x105);        // MPC105
  }
  else if (!strcmp(game.stepping, "1.0"))
  {
    ppc_config.pvr = PPC_MODEL_603R;  // 66 MHz
    ppc_config.bus_frequency = BUS_FREQUENCY_66MHZ;
    ppc_config.bus_frequency_multiplier = 0x10; // 1X multiplier
    mpc10x_set_model(&PCIBridge, 0x105);        // MPC105
  }
  else
  {
    ErrorLog("Cannot configure Model 3 because game uses unrecognized stepping (%s).", game.stepping);
    return Result::FAIL;
  }

  // Initialize CPU
  ppc_init(&ppc_config);
  ppc_attach_bus(&m_bus);
  ppc_set_ram_ptr(ram);  // JIT inline RAM fast-path
  PPCFetchRegions[0].start = 0;
  PPCFetchRegions[0].end = 0x007FFFFF;
  PPCFetchRegions[0].ptr = (UINT32 *) ram;
  PPCFetchRegions[1].start = 0xFF800000;
  PPCFetchRegions[1].end = 0xFFFFFFFF;
  PPCFetchRegions[1].ptr = (UINT32 *) crom;
  PPCFetchRegions[2].start = 0;
  PPCFetchRegions[2].end = 0;
  PPCFetchRegions[2].ptr = NULL;
  ppc_set_fetch(PPCFetchRegions);

  // Initialize Real3D
  m_stepping = ((game.stepping[0] - '0') << 4) | (game.stepping[2] - '0');
  real3d_set_stepping(&GPU, m_stepping);
  jtag_set_stepping(&m_jtag, m_stepping);

  // MPEG board (if present)
  if (rom_set_region_size(rom_set, "mpeg_program"))
  {
    const bool emulateDSB = config_get_bool(&m_config, "EmulateDSB", false);
    if (!strcmp(game.mpeg_board, "DSB1") || !strcmp(game.mpeg_board, "DSB2"))
    {
      const bool type2 = !strcmp(game.mpeg_board, "DSB2");
      if (type2)
        byte_swap16(dsbROM, 128*1024); // 68K program needs to be byte swapped
      DSB = dsb_create(type2 ? DSB_TYPE_2 : DSB_TYPE_1, dsbROM, mpegROM, emulateDSB);
      if (NULL == DSB)
        return ErrorLog("Insufficient memory for Digital Sound Board object.");
    }
    else if (!*game.mpeg_board)
      ErrorLog("No MPEG board type defined in game XML for MPEG ROMs.");
    else
      ErrorLog("Unknown MPEG board type '%s'. Only 'DSB1' and 'DSB2' are supported.", game.mpeg_board);
  }
  SoundBoard.dsb = DSB;
  // Games with swapped channels have them swapped back
  SoundBoard.flip_game = game.audio == GAME_AUDIO_STEREO_RL || game.audio == GAME_AUDIO_QUAD_1_FRL_2_RRL ||
      game.audio == GAME_AUDIO_QUAD_1_RRL_2_FRL;

  // Drive board (if present). The ski board's is simulated and has no program.
  {
    const bool hasProgram = rom_set_region_size(rom_set, "driveboard_program") != 0;
    drive_board_host_t host;
    int type = DRIVE_BOARD_TYPE_NONE;   // presents itself as not attached
    host.object = this;
    host.position = DrivePosition;
    host.effect = DriveEffect;
    host.digit = DriveDigit;
    if (hasProgram || game.drive_board == DRIVE_BOARD_TYPE_SKI)
      type = game.drive_board;
    drive_board_free(&DriveBoard);
    if (!drive_board_init(&DriveBoard, type, driveROM, &host))
      return Result::FAIL;
  }

  // Security board encryption device
  crypto_init(&m_cryptoDevice, game.encryption_key, this, ReadSecurityRAM);

  InfoLog("Title:          %s%s%s%s", game.title, *game.version ? " (" : "", game.version, *game.version ? ")" : "");
  InfoLog("ROM Set:        %s", game.name);
  InfoLog("Developer:      %s", game.manufacturer);
  InfoLog("Year:           %u", game.year);
  InfoLog("Stepping:       %s", game.stepping);
  if (DSB)
    InfoLog("Extra Hardware: Digital Sound Board (Type %s)", game.mpeg_board);
  if (drive_board_attached(&DriveBoard))
    InfoLog("Extra Hardware: %s", DriveBoard.type == DRIVE_BOARD_TYPE_BILLBOARD ? "Billboard" : "Drive Board");
  if (game.encryption_key)
    InfoLog("Extra Hardware: Security Board");
  if (game.netboard_present)
    InfoLog("Extra Hardware: Net Board");

  m_game = game;
  AttachNetBoard();
  return Result::OKAY;
}

void CModel3::AttachRenderers(render2d_t *Render2DPtr, const real3d_renderer_t *Render3DPtr, super_aa_t *superAA)
{
  Render2D = Render2DPtr;
  real3d_attach_renderer(&GPU, Render3DPtr);
  m_superAA = superAA;
}

void CModel3::AttachInputs(inputs_t *InputsPtr)
{
  Inputs = InputsPtr;

  DebugLog("Model 3 attached inputs\n");
}

void CModel3::AttachOutputs(outputs_t *OutputsPtr)
{
  Outputs = OutputsPtr;

  DebugLog("Model 3 attached outputs\n");
}

constexpr static int RAM_SIZE			= 0x800000;		//8MB
constexpr static int CROM_SIZE			= 0x800000;		//8MB
constexpr static int CROMxx_SIZE		= 0x8000000;	//128MB
constexpr static int VROM_SIZE			= 0x4000000;	//64MB
constexpr static int BACKUPRAM_SIZE		= 0x20000;		//128KB
constexpr static int SECURITYRAM_SIZE	= 0x20000;		//128KB
constexpr static int SOUNDROM_SIZE		= 0x80000;		//512KB
constexpr static int SAMPLEROM_SIZE		= 0x1000000;	//16MB
constexpr static int DSBPROGROM_SIZE	= 0x20000;		//128KB
constexpr static int DSBMPEGROM_SIZE	= 0x1000000;	//16MB
constexpr static int DRIVEROM_SIZE		= 0x10000;		//64KB
constexpr static int NETBUFFER_SIZE		= 0x20000;		//128KB
constexpr static int NETRAM_SIZE		= 0x10000;		//64KB

constexpr static int MEM_POOL_SIZE		= RAM_SIZE + CROM_SIZE +
                                        CROMxx_SIZE + VROM_SIZE +
                                        BACKUPRAM_SIZE + SECURITYRAM_SIZE +
                                        SOUNDROM_SIZE + SAMPLEROM_SIZE +
                                        DSBPROGROM_SIZE + DSBMPEGROM_SIZE +
                                        DRIVEROM_SIZE + NETBUFFER_SIZE +
                                        NETRAM_SIZE;

constexpr static int RAM_OFFSET			= 0;
constexpr static int CROM_OFFSET		= RAM_OFFSET + RAM_SIZE;
constexpr static int CROMxx_OFFSET		= CROM_OFFSET + CROM_SIZE;
constexpr static int VROM_OFFSET		= CROMxx_OFFSET + CROMxx_SIZE;
constexpr static int BACKUPRAM_OFFSET	= VROM_OFFSET + VROM_SIZE;
constexpr static int SECURITYRAM_OFFSET	= BACKUPRAM_OFFSET + BACKUPRAM_SIZE;
constexpr static int SOUNDROM_OFFSET	= SECURITYRAM_OFFSET + SECURITYRAM_SIZE;
constexpr static int SAMPLEROM_OFFSET	= SOUNDROM_OFFSET + SOUNDROM_SIZE;
constexpr static int DSBPROGROM_OFFSET	= SAMPLEROM_OFFSET + SAMPLEROM_SIZE;
constexpr static int DSBMPEGROM_OFFSET	= DSBPROGROM_OFFSET + DSBPROGROM_SIZE;
constexpr static int DRIVEROM_OFFSET	= DSBMPEGROM_OFFSET + DSBMPEGROM_SIZE;
constexpr static int NETBUFFER_OFFSET	= DRIVEROM_OFFSET + DRIVEROM_SIZE;
constexpr static int NETRAM_OFFSET		= NETBUFFER_OFFSET + NETBUFFER_SIZE;

// Model 3 initialization. Some initialization is deferred until ROMs are loaded in LoadROMSet()
BUS_CLASS_READ(CModel3, BusRead8, UINT8, CModel3::Read8)
BUS_CLASS_READ(CModel3, BusRead16, UINT16, CModel3::Read16)
BUS_CLASS_READ(CModel3, BusRead32, UINT32, CModel3::Read32)
BUS_CLASS_READ(CModel3, BusRead64, UINT64, CModel3::Read64)
BUS_CLASS_WRITE(CModel3, BusWrite8, UINT8, CModel3::Write8)
BUS_CLASS_WRITE(CModel3, BusWrite16, UINT16, CModel3::Write16)
BUS_CLASS_WRITE(CModel3, BusWrite32, UINT32, CModel3::Write32)
BUS_CLASS_WRITE(CModel3, BusWrite64, UINT64, CModel3::Write64)

Result CModel3::Init(void)
{
  constexpr float memSizeMB = (float)MEM_POOL_SIZE / (float)0x100000;

  // Allocate all memory for ROMs and PPC RAM
  memoryPool = new(std::nothrow) UINT8[MEM_POOL_SIZE];
  if (NULL == memoryPool)
    return ErrorLog("Insufficient memory for Model 3 object (needs %1.1f MB).", memSizeMB);
  memset(memoryPool, 0, MEM_POOL_SIZE);

  // Set up pointers
  ram = &memoryPool[RAM_OFFSET];
  crom = &memoryPool[CROM_OFFSET];
  vrom = &memoryPool[VROM_OFFSET];
  soundROM = &memoryPool[SOUNDROM_OFFSET];
  sampleROM = &memoryPool[SAMPLEROM_OFFSET];
  dsbROM = &memoryPool[DSBPROGROM_OFFSET];
  mpegROM = &memoryPool[DSBMPEGROM_OFFSET];
  backupRAM = &memoryPool[BACKUPRAM_OFFSET];
  securityRAM = &memoryPool[SECURITYRAM_OFFSET];
  driveROM = &memoryPool[DRIVEROM_OFFSET];
  netRAM = &memoryPool[NETRAM_OFFSET];
  netBuffer = &memoryPool[NETBUFFER_OFFSET];

  SetCROMBank(0xFF);

  // Initialize other devices (PowerPC, DSB, and security board initialized after ROMs loaded)
  bus_init(&m_bus, this);
  m_bus.read8 = BusRead8;
  m_bus.read16 = BusRead16;
  m_bus.read32 = BusRead32;
  m_bus.read64 = BusRead64;
  m_bus.write8 = BusWrite8;
  m_bus.write16 = BusWrite16;
  m_bus.write32 = BusWrite32;
  m_bus.write64 = BusWrite64;
  irq_reset(&IRQ);
  pci_bus_init(&PCIBus);
  mpc10x_init(&PCIBridge, &PCIBus);
  scsi_init(&SCSI, &m_bus, &IRQ, 0x100);  // SCSI is actually a non-maskable interrupt, so we give it a bit number outside of 8-bit range
  rtc_init(&RTC);
  eeprom_init(&EEPROM);
  jtag_init(&m_jtag, &GPU, real3d_write_jtag_modeword);
  crypto_init(&m_cryptoDevice, 0, this, ReadSecurityRAM);
  tilegen_free(&TileGen);
  if (!tilegen_init(&TileGen, &IRQ))
    return Result::FAIL;
  if (!real3d_init(&GPU, vrom, &m_bus, &IRQ, 0x100, m_gpuMultiThreaded)) // same for Real3D DMA interrupt
    return Result::FAIL;
  if (!sound_board_init(&SoundBoard, soundROM, sampleROM, config_get_float(&m_config, "Balance", 0.0f),
      config_get_float(&m_config, "BalanceLeftRight", 0.0f), config_get_float(&m_config, "BalanceFrontRear", 0.0f),
      config_get_bool(&m_config, "LegacySoundDSP", false)))
    return ErrorLog("Insufficient memory for sound board.");

  pci_bus_attach(&PCIBus, 13, &GPU, real3d_read_pci_config_space, real3d_write_pci_config_space);
  pci_bus_attach(&PCIBus, 14, &SCSI, scsi_pci_read, scsi_pci_write);
  pci_bus_attach(&PCIBus, 16, this, ReadPCIConfigSpace, WritePCIConfigSpace);


  DebugLog("Initialized Model 3 (allocated %1.1f MB)\n", memSizeMB);

  return Result::OKAY;
}

drive_board_t *CModel3::GetDriveBoard(void)
{
  return &DriveBoard;
}

/*
 * What the drive board has of the machine: the position of the wheel, of the
 * stick or of the ski poles, the motors behind them, and the digits of a
 * billboard. From the drive board's thread when there is one.
 */
static input_t *DriveAxis(inputs_t *inputs, int type, unsigned axis)
{
  if (!inputs)
    return NULL;
  switch (type)
  {
  case DRIVE_BOARD_TYPE_WHEEL:    return &inputs->steering;
  case DRIVE_BOARD_TYPE_JOYSTICK: return axis == DRIVE_AXIS_Y ? &inputs->analog_joy_y : &inputs->analog_joy_x;
  case DRIVE_BOARD_TYPE_SKI:      return &inputs->ski_x;
  default:                        return NULL;
  }
}

UINT8 CModel3::DrivePosition(void *object, unsigned axis)
{
  const CModel3 *model3 = static_cast<const CModel3 *>(object);
  const input_t *input = DriveAxis(model3->Inputs, model3->DriveBoard.type, axis);
  return input ? (UINT8)input->value : 0x80;
}

void CModel3::DriveEffect(void *object, unsigned axis, int effect, float force)
{
  const CModel3 *model3 = static_cast<const CModel3 *>(object);
  const input_t *input = DriveAxis(model3->Inputs, model3->DriveBoard.type, axis);
  if (input)
    inputs_effect(model3->Inputs, input, effect, force);
}

void CModel3::DriveDigit(void *object, unsigned index, UINT8 data)
{
  CModel3 *model3 = static_cast<CModel3 *>(object);
  if (model3->Outputs != NULL && index < 5)
    model3->Outputs->values[OUTPUT_BILLBOARD1 + index] = data;
}

void CModel3::AttachNetBoard(void)
{
  net_board_init(&NetBoard, netRAM, netBuffer, m_game.name, m_game.parent,
      m_game.netboard_present && config_get_bool(&m_config, "Network", false),
      config_get_unsigned(&m_config, "NetworkCabinets", 0));
  m_runNetBoard = strcmp(m_game.stepping, "1.0") && NetBoard.attached;
}

CModel3::CModel3(const config_t &config)
  : m_config(config),
    m_multiThreaded(config_get_bool(&config, "MultiThreaded", false)),
    m_gpuMultiThreaded(config_get_bool(&config, "GPUMultiThreaded", false)),
    m_superAA(nullptr)
{
  // Initialize pointers so dtor can know whether to free them
  memoryPool = NULL;

  // Various uninitialized pointers
  memset(&GPU, 0, sizeof(GPU));
  memset(&TileGen, 0, sizeof(TileGen));
  Render2D = NULL;
  Inputs = NULL;
  Outputs = NULL;
  ram = NULL;
  crom = NULL;
  vrom = NULL;
  soundROM = NULL;
  sampleROM = NULL;
  dsbROM = NULL;
  mpegROM = NULL;
  cromBank = NULL;
  backupRAM = NULL;
  securityRAM = NULL;
  netRAM = NULL;
  netBuffer = NULL;

  DSB = NULL;
  memset(&SoundBoard, 0, sizeof(SoundBoard));
  memset((void *)&DriveBoard, 0, sizeof(DriveBoard));

  memset(&NetBoard, 0, sizeof(NetBoard));
  m_runNetBoard = false;

  securityPtr = 0;

  startedThreads = false;
  m_skipRender = false;

  m_stepping = 0;
  inputBank = 0;
  serialFIFO1 = 0;
  serialFIFO2 = 0;
  gunReg = 0;
  adcChannel = 0;

  midiCtrlPort = 0;
  driveROM = nullptr;
  OutputRegister[0] = OutputRegister[1] = 0;
  cromBankReg = 0;
  memset(PPCFetchRegions, 0, sizeof(PPCFetchRegions));
  gpusReady = false;
  memset(&timings, 0, sizeof(FrameTimings));
  m_soundTicks = 0;
  m_audio = NULL;
  m_audioFrames = 0;

  DebugLog("Built Model 3\n");
}

// Dumps a memory region to a file for debugging purposes
#if 0
static void Dump(const char *file, uint8_t *buf, size_t size, bool reverse32, bool reverse16)
{
  FILE *fp = fopen(file, "wb");
  if (NULL != fp)
  {
    if (reverse32)
      byte_swap32(buf, size);
    else if (reverse16)
      byte_swap16(buf, size);
    fwrite(buf, sizeof(UINT8), size, fp);
    fclose(fp);
    printf("dumped %s\n", file);
  }
  else
    printf("unable to dump %s\n", file);
}
#endif

CModel3::~CModel3(void)
{
  // Debug: dump some files
  //Dump("ram", ram, 0x800000, true, false);
  //Dump("vrom", vrom, 0x4000000, true, false);
  //Dump("crom", crom, 0x800000, true, false);
  //Dump("bankedCrom", &crom[0x800000], 0x7000000, true, false);
  //Dump("soundROM", soundROM, 0x80000, false, true);
  //Dump("sampleROM", sampleROM, 0x800000, false, true);

  // Stop all threads
  StopThreads();

  // Free memory
  if (memoryPool != NULL)
  {
    delete [] memoryPool;
    memoryPool = NULL;
  }

  free(DSB);
  free(SoundBoard.memory_pool);
  DSB = NULL;
  memset(&SoundBoard, 0, sizeof(SoundBoard));

  drive_board_free(&DriveBoard);
  tilegen_free(&TileGen);

  // The texture sheet as pictures, in every format it is read in
  if (GPU.texture_ram && config_get_bool(&m_config, "DumpTextures", false))
  {
    const uint8_t *textures = reinterpret_cast<const uint8_t *>(GPU.texture_ram);
    bmp_write("textures_t1rgb5_contour.bmp", BMP_FORMAT_T1RGB5, textures, 2048, 2048, false);
    printf("Wrote textures as T1RGB5 (contour bit enabled) to 'textures_t1rgb5_contour.bmp'\n");
    bmp_write("textures_t1rgb5_opaque.bmp", BMP_FORMAT_T1RGB5_OPAQUE, textures, 2048, 2048, false);
    printf("Wrote textures as T1RGB5 (contour bit ignored) to 'textures_t1rgb5_opaque.bmp'\n");
    bmp_write("textures_a4l4_lo.bmp", BMP_FORMAT_A4L4_LOW, textures, 2048, 2048, false);
    printf("Wrote textures as A4L4 (low) to 'textures_a4l4_lo.bmp'\n");
    bmp_write("textures_l4a4_lo.bmp", BMP_FORMAT_L4A4_LOW, textures, 2048, 2048, false);
    printf("Wrote textures as L4A4 (low) to 'textures_l4a4_lo.bmp'\n");
    bmp_write("textures_a4l4_hi.bmp", BMP_FORMAT_A4L4_HIGH, textures, 2048, 2048, false);
    printf("Wrote textures as A4L4 (high) to 'textures_a4l4_hi.bmp'\n");
    bmp_write("textures_l4a4_hi.bmp", BMP_FORMAT_L4A4_HIGH, textures, 2048, 2048, false);
    printf("Wrote textures as L4A4 (high) to 'textures_l4a4_hi.bmp'\n");
    bmp_write("textures_l8_lo.bmp", BMP_FORMAT_L8_LOW, textures, 2048, 2048, false);
    printf("Wrote textures as L8 (low) to 'textures_l8_lo.bmp'\n");
    bmp_write("textures_l8_hi.bmp", BMP_FORMAT_L8_HIGH, textures, 2048, 2048, false);
    printf("Wrote textures as L8 (high) to 'textures_l8_hi.bmp'\n");
    bmp_write("textures_rgba4.bmp", BMP_FORMAT_RGBA4, textures, 2048, 2048, false);
    printf("Wrote textures as RGBA4 to 'textures_rgba4.bmp'\n");
    bmp_write("textures_l4_0.bmp", BMP_FORMAT_L4_0, textures, 2048, 2048, false);
    printf("Wrote textures as L4 (channel 0) to 'textures_l4_0.bmp'\n");
    bmp_write("textures_l4_1.bmp", BMP_FORMAT_L4_1, textures, 2048, 2048, false);
    printf("Wrote textures as L4 (channel 1) to 'textures_l4_1.bmp'\n");
    bmp_write("textures_l4_2.bmp", BMP_FORMAT_L4_2, textures, 2048, 2048, false);
    printf("Wrote textures as L4 (channel 2) to 'textures_l4_2.bmp'\n");
    bmp_write("textures_l4_3.bmp", BMP_FORMAT_L4_3, textures, 2048, 2048, false);
    printf("Wrote textures as L4 (channel 3) to 'textures_l4_3.bmp'\n");
  }
  real3d_free(&GPU);

  net_packet_connect(NULL, 1);
  net_link_connect(NULL);

  Inputs = NULL;
  Outputs = NULL;
  ram = NULL;
  crom = NULL;
  vrom = NULL;
  soundROM = NULL;
  sampleROM = NULL;
  dsbROM = NULL;
  mpegROM = NULL;
  cromBank = NULL;
  backupRAM = NULL;
  securityRAM = NULL;
  netRAM = NULL;
  netBuffer = NULL;

  DebugLog("Destroyed Model 3\n");
}
