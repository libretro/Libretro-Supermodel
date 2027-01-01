/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * Inputs.c
 *
 * The controls of the cabinets, and the parts of devices they are mapped to.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <compat/msvc.h>
#else
#include <strings.h>
#endif

#include <compat/posix_string.h>
#include <compat/strl.h>
#include <retro_miscellaneous.h>

#include "Game.h"
#include "Inputs/Inputs.h"
#include "OSD/Logger.h"

#define MAX_MAPPING   256
#define ANY_DEVICE    (-1)
#define RAMP_MAX      10000      /* of a switch that is used as something analog */
#define NO_INPUT      (-1)

enum input_kind
{
   INPUT_KIND_SWITCH = 0,
   INPUT_KIND_ANALOG,
   INPUT_KIND_AXIS,
   INPUT_KIND_GEAR_SHIFT,
   INPUT_KIND_TRIGGER
};

enum input_part_kind
{
   INPUT_PART_KEY = 0,
   INPUT_PART_MOUSE_AXIS,
   INPUT_PART_MOUSE_BUTTON,
   INPUT_PART_JOY_AXIS,
   INPUT_PART_JOY_POV,
   INPUT_PART_JOY_BUTTON
};

/* What part of an axis counts, in the order of axis_directions */
enum input_direction
{
   INPUT_DIRECTION_FULL = 0,
   INPUT_DIRECTION_INVERTED,
   INPUT_DIRECTION_POSITIVE,
   INPUT_DIRECTION_NEGATIVE
};

enum input_type
{
   INPUT_TYPE_EMPTY = 0,   /* there is no such part, so it is never used */
   INPUT_TYPE_SWITCH,
   INPUT_TYPE_HALF_AXIS,
   INPUT_TYPE_FULL_AXIS
};

/* A part of one device */
struct input_source
{
   /* A switch used as something analog moves by so much a poll */
   int      ramp;
   int      ramp_up;
   int      ramp_down;
   /* An axis: its raw values, with the dead zone and where the end counts as reached */
   int      off;
   int      positive_dead;
   int      positive_end;
   int      negative_dead;
   int      negative_end;
   double   dead_zone;     /* of a mouse, whose range is the picture's */
   uint16_t codes[2];      /* of a key */
   uint8_t  kind;          /* enum input_part_kind */
   uint8_t  device;
   uint8_t  number;        /* of the axis, POV direction or button */
   uint8_t  direction;     /* enum input_direction */
   bool     inverted;      /* the axis has its greatest value at its negative end */
};

/* A part as mappings name it: of one device or of any, the first that is used */
struct input_part
{
   uint16_t codes[2];
   uint16_t first_source;
   uint16_t num_sources;
   int8_t   device;
   uint8_t  kind;
   uint8_t  number;
   uint8_t  direction;
   uint8_t  type;          /* enum input_type */
};

/* One thing of a mapping. Those up to one that is the last have to be used all. */
struct input_term
{
   uint16_t part;
   uint8_t  type;          /* the part's */
   bool     negated;
   bool     last;
};

struct input_definition
{
   const char *id;
   const char *mapping;
   uint32_t    games;
   int16_t     index;
   int16_t     negative;      /* the inputs that are the halves of an axis */
   int16_t     positive;
   uint16_t    min;
   uint16_t    off;
   uint16_t    max;
   uint8_t     kind;
};

#define INPUT_INDEX(member) ((int16_t)(offsetof(inputs_t, member) / sizeof(input_t)))
#define DEFINITION(id, mapping, kind, games, member, negative, positive, min, off, max) \
   { id, mapping, GAME_INPUT_##games, INPUT_INDEX(member), negative, positive, min, off, max, \
     INPUT_KIND_##kind }
#define HOTKEY(id, mapping, member) \
   DEFINITION(id, mapping, SWITCH, UI, member, NO_INPUT, NO_INPUT, 0, 0, 1)
#define SWITCH(id, games, member) \
   DEFINITION(id, NULL, SWITCH, games, member, NO_INPUT, NO_INPUT, 0, 0, 1)
#define ANALOG(id, games, member) \
   DEFINITION(id, NULL, ANALOG, games, member, NO_INPUT, NO_INPUT, 0, 0, 0xFF)
#define AXIS(id, games, member, negative, positive, min, off, max) \
   DEFINITION(id, NULL, AXIS, games, member, INPUT_INDEX(negative), INPUT_INDEX(positive), \
         min, off, max)

/* In the order they are polled: what one is made of comes before it */
static const struct input_definition definitions[] = {
   HOTKEY("UIExit", "KEY_ESCAPE", ui_exit),
   HOTKEY("UIReset", "KEY_ALT+KEY_R", ui_reset),
   HOTKEY("UIPause", "KEY_ALT+KEY_P", ui_pause),
   HOTKEY("UISaveState", "KEY_F5", ui_save_state),
   HOTKEY("UIChangeSlot", "KEY_F6", ui_change_slot),
   HOTKEY("UILoadState", "KEY_F7", ui_load_state),
   HOTKEY("UIMusicVolUp", "KEY_F10", ui_music_vol_up),
   HOTKEY("UIMusicVolDown", "KEY_F9", ui_music_vol_down),
   HOTKEY("UISoundVolUp", "KEY_F12", ui_sound_vol_up),
   HOTKEY("UISoundVolDown", "KEY_F11", ui_sound_vol_down),
   HOTKEY("UIClearNVRAM", "KEY_ALT+KEY_N", ui_clear_nvram),
   HOTKEY("UISelectCrosshairs", "KEY_ALT+KEY_I", ui_select_crosshairs),
   HOTKEY("UIScreenShot", "KEY_ALT+KEY_S", ui_screenshot),

   SWITCH("Start1", COMMON, start[0]),
   SWITCH("Start2", COMMON, start[1]),
   SWITCH("Coin1", COMMON, coin[0]),
   SWITCH("Coin2", COMMON, coin[1]),
   SWITCH("ServiceA", COMMON, service[0]),
   SWITCH("ServiceB", COMMON, service[1]),
   SWITCH("TestA", COMMON, test[0]),
   SWITCH("TestB", COMMON, test[1]),

   SWITCH("JoyUp", JOYSTICK1, up[0]),
   SWITCH("JoyDown", JOYSTICK1, down[0]),
   SWITCH("JoyLeft", JOYSTICK1, left[0]),
   SWITCH("JoyRight", JOYSTICK1, right[0]),

   SWITCH("JoyUp2", JOYSTICK2, up[1]),
   SWITCH("JoyDown2", JOYSTICK2, down[1]),
   SWITCH("JoyLeft2", JOYSTICK2, left[1]),
   SWITCH("JoyRight2", JOYSTICK2, right[1]),

   SWITCH("Punch", FIGHTING, punch[0]),
   SWITCH("Kick", FIGHTING, kick[0]),
   SWITCH("Guard", FIGHTING, guard[0]),
   SWITCH("Escape", FIGHTING, escape[0]),
   SWITCH("Punch2", FIGHTING, punch[1]),
   SWITCH("Kick2", FIGHTING, kick[1]),
   SWITCH("Guard2", FIGHTING, guard[1]),
   SWITCH("Escape2", FIGHTING, escape[1]),

   SWITCH("Start3", PLAYERS4, more_start[0]),
   SWITCH("Coin3", PLAYERS4, more_coin[0]),
   SWITCH("JoyUp3", PLAYERS4, more_up[0]),
   SWITCH("JoyDown3", PLAYERS4, more_down[0]),
   SWITCH("JoyLeft3", PLAYERS4, more_left[0]),
   SWITCH("JoyRight3", PLAYERS4, more_right[0]),
   SWITCH("Punch3", PLAYERS4, more_buttons[0][0]),
   SWITCH("Kick3", PLAYERS4, more_buttons[0][1]),
   SWITCH("Guard3", PLAYERS4, more_buttons[0][2]),
   SWITCH("Escape3", PLAYERS4, more_buttons[0][3]),
   SWITCH("Start4", PLAYERS4, more_start[1]),
   SWITCH("Coin4", PLAYERS4, more_coin[1]),
   SWITCH("JoyUp4", PLAYERS4, more_up[1]),
   SWITCH("JoyDown4", PLAYERS4, more_down[1]),
   SWITCH("JoyLeft4", PLAYERS4, more_left[1]),
   SWITCH("JoyRight4", PLAYERS4, more_right[1]),
   SWITCH("Punch4", PLAYERS4, more_buttons[1][0]),
   SWITCH("Kick4", PLAYERS4, more_buttons[1][1]),
   SWITCH("Guard4", PLAYERS4, more_buttons[1][2]),
   SWITCH("Escape4", PLAYERS4, more_buttons[1][3]),
   SWITCH("Start5", PLAYERS6, more_start[2]),
   SWITCH("Coin5", PLAYERS6, more_coin[2]),
   SWITCH("JoyUp5", PLAYERS6, more_up[2]),
   SWITCH("JoyDown5", PLAYERS6, more_down[2]),
   SWITCH("JoyLeft5", PLAYERS6, more_left[2]),
   SWITCH("JoyRight5", PLAYERS6, more_right[2]),
   SWITCH("Punch5", PLAYERS6, more_buttons[2][0]),
   SWITCH("Kick5", PLAYERS6, more_buttons[2][1]),
   SWITCH("Guard5", PLAYERS6, more_buttons[2][2]),
   SWITCH("Escape5", PLAYERS6, more_buttons[2][3]),
   SWITCH("Start6", PLAYERS6, more_start[3]),
   SWITCH("Coin6", PLAYERS6, more_coin[3]),
   SWITCH("JoyUp6", PLAYERS6, more_up[3]),
   SWITCH("JoyDown6", PLAYERS6, more_down[3]),
   SWITCH("JoyLeft6", PLAYERS6, more_left[3]),
   SWITCH("JoyRight6", PLAYERS6, more_right[3]),
   SWITCH("Punch6", PLAYERS6, more_buttons[3][0]),
   SWITCH("Kick6", PLAYERS6, more_buttons[3][1]),
   SWITCH("Guard6", PLAYERS6, more_buttons[3][2]),
   SWITCH("Escape6", PLAYERS6, more_buttons[3][3]),

   SWITCH("Shift", SPIKEOUT, shift),
   SWITCH("Beat", SPIKEOUT, beat),
   SWITCH("Charge", SPIKEOUT, charge),
   SWITCH("Jump", SPIKEOUT, jump),

   SWITCH("ShortPass", SOCCER, short_pass[0]),
   SWITCH("LongPass", SOCCER, long_pass[0]),
   SWITCH("Shoot", SOCCER, shoot[0]),
   SWITCH("ShortPass2", SOCCER, short_pass[1]),
   SWITCH("LongPass2", SOCCER, long_pass[1]),
   SWITCH("Shoot2", SOCCER, shoot[1]),

   ANALOG("SteeringLeft", VEHICLE, steering_left),
   ANALOG("SteeringRight", VEHICLE, steering_right),
   AXIS("Steering", VEHICLE, steering, steering_left, steering_right, 0, 0x80, 0xFF),
   ANALOG("Accelerator", VEHICLE, accelerator),
   ANALOG("Brake", VEHICLE, brake),
   SWITCH("GearShiftUp", VEHICLE, gear_shift_up),
   SWITCH("GearShiftDown", VEHICLE, gear_shift_down),

   SWITCH("GearShift1", SHIFT4, gear_shift[0]),
   SWITCH("GearShift2", SHIFT4, gear_shift[1]),
   SWITCH("GearShift3", SHIFT4, gear_shift[2]),
   SWITCH("GearShift4", SHIFT4, gear_shift[3]),
   SWITCH("GearShiftN", SHIFT4, gear_shift_neutral),
   DEFINITION("GearShift", NULL, GEAR_SHIFT, SHIFT4, gear_shift4, NO_INPUT, NO_INPUT, 0, 1, 4),

   SWITCH("VR1", VR4, vr[0]),
   SWITCH("VR2", VR4, vr[1]),
   SWITCH("VR3", VR4, vr[2]),
   SWITCH("VR4", VR4, vr[3]),

   ANALOG("SteeringLeft2", VEHICLE2, steering2_left),
   ANALOG("SteeringRight2", VEHICLE2, steering2_right),
   AXIS("Steering2", VEHICLE2, steering2, steering2_left, steering2_right, 0, 0x80, 0xFF),
   ANALOG("Accelerator2", VEHICLE2, accelerator2),
   ANALOG("Brake2", VEHICLE2, brake2),
   SWITCH("GearShiftUp2", VEHICLE2, gear_shift2_up),
   SWITCH("GearShiftDown2", VEHICLE2, gear_shift2_down),
   SWITCH("SecondVR1", VEHICLE2, vr_second[0]),
   SWITCH("SecondVR2", VEHICLE2, vr_second[1]),
   SWITCH("SecondVR3", VEHICLE2, vr_second[2]),

   SWITCH("ViewChange", VIEWCHANGE, view_change),

   SWITCH("HandBrake", HANDBRAKE, hand_brake),

   ANALOG("RearBrake", HARLEY, rear_brake),
   SWITCH("MusicSelect", HARLEY, music_select),

   SWITCH("TwinJoyTurnLeft", TWIN_JOYSTICKS, twin_joy_turn_left),
   SWITCH("TwinJoyTurnRight", TWIN_JOYSTICKS, twin_joy_turn_right),
   SWITCH("TwinJoyForward", TWIN_JOYSTICKS, twin_joy_forward),
   SWITCH("TwinJoyReverse", TWIN_JOYSTICKS, twin_joy_reverse),
   SWITCH("TwinJoyStrafeLeft", TWIN_JOYSTICKS, twin_joy_strafe_left),
   SWITCH("TwinJoyStrafeRight", TWIN_JOYSTICKS, twin_joy_strafe_right),
   SWITCH("TwinJoyJump", TWIN_JOYSTICKS, twin_joy_jump),
   SWITCH("TwinJoyCrouch", TWIN_JOYSTICKS, twin_joy_crouch),
   SWITCH("TwinJoyLeft1", TWIN_JOYSTICKS, twin_joy_left1),
   SWITCH("TwinJoyLeft2", TWIN_JOYSTICKS, twin_joy_left2),
   SWITCH("TwinJoyRight1", TWIN_JOYSTICKS, twin_joy_right1),
   SWITCH("TwinJoyRight2", TWIN_JOYSTICKS, twin_joy_right2),
   SWITCH("TwinJoyUp1", TWIN_JOYSTICKS, twin_joy_up1),
   SWITCH("TwinJoyUp2", TWIN_JOYSTICKS, twin_joy_up2),
   SWITCH("TwinJoyDown1", TWIN_JOYSTICKS, twin_joy_down1),
   SWITCH("TwinJoyDown2", TWIN_JOYSTICKS, twin_joy_down2),
   SWITCH("TwinJoyShot1", TWIN_JOYSTICKS, twin_joy_shot1),
   SWITCH("TwinJoyShot2", TWIN_JOYSTICKS, twin_joy_shot2),
   SWITCH("TwinJoyTurbo1", TWIN_JOYSTICKS, twin_joy_turbo1),
   SWITCH("TwinJoyTurbo2", TWIN_JOYSTICKS, twin_joy_turbo2),

   ANALOG("AnalogJoyLeft", ANALOG_JOYSTICK, analog_joy_left),
   ANALOG("AnalogJoyRight", ANALOG_JOYSTICK, analog_joy_right),
   ANALOG("AnalogJoyUp", ANALOG_JOYSTICK, analog_joy_up),
   ANALOG("AnalogJoyDown", ANALOG_JOYSTICK, analog_joy_down),
   AXIS("AnalogJoyX", ANALOG_JOYSTICK, analog_joy_x, analog_joy_left, analog_joy_right, 0, 0x80, 0xFF),
   AXIS("AnalogJoyY", ANALOG_JOYSTICK, analog_joy_y, analog_joy_up, analog_joy_down, 0, 0x80, 0xFF),
   SWITCH("AnalogJoyTrigger", ANALOG_JOYSTICK, analog_joy_trigger1),
   SWITCH("AnalogJoyTrigger2", ANALOG_JOYSTICK, analog_joy_trigger2),
   SWITCH("AnalogJoyEvent", ANALOG_JOYSTICK, analog_joy_event1),
   SWITCH("AnalogJoyEvent2", ANALOG_JOYSTICK, analog_joy_event2),

   ANALOG("Throttle", THROTTLE, throttle),
   SWITCH("ThrottleUp", THROTTLE, throttle_up),
   SWITCH("ThrottleDown", THROTTLE, throttle_down),
   SWITCH("FlightView1", FLIGHT_VIEW4, flight_view[0]),
   SWITCH("FlightView2", FLIGHT_VIEW4, flight_view[1]),
   SWITCH("FlightView3", FLIGHT_VIEW4, flight_view[2]),
   SWITCH("FlightView4", FLIGHT_VIEW4, flight_view[3]),

   ANALOG("AnalogJoy2Left", ANALOG_JOYSTICK2, analog_joy2_left),
   ANALOG("AnalogJoy2Right", ANALOG_JOYSTICK2, analog_joy2_right),
   ANALOG("AnalogJoy2Up", ANALOG_JOYSTICK2, analog_joy2_up),
   ANALOG("AnalogJoy2Down", ANALOG_JOYSTICK2, analog_joy2_down),
   AXIS("AnalogJoy2X", ANALOG_JOYSTICK2, analog_joy2_x, analog_joy2_left, analog_joy2_right, 0, 0x80, 0xFF),
   AXIS("AnalogJoy2Y", ANALOG_JOYSTICK2, analog_joy2_y, analog_joy2_up, analog_joy2_down, 0, 0x80, 0xFF),
   SWITCH("AnalogJoy2Trigger", ANALOG_JOYSTICK2, analog_joy2_trigger1),
   SWITCH("AnalogJoy2Trigger2", ANALOG_JOYSTICK2, analog_joy2_trigger2),
   SWITCH("ThrottleUp2", THROTTLE2, throttle2_up),
   SWITCH("ThrottleDown2", THROTTLE2, throttle2_down),

   ANALOG("GunLeft", GUN1, gun_left[0]),
   ANALOG("GunRight", GUN1, gun_right[0]),
   ANALOG("GunUp", GUN1, gun_up[0]),
   ANALOG("GunDown", GUN1, gun_down[0]),
   AXIS("GunX", GUN1, gun_x[0], gun_left[0], gun_right[0], 150, 400, 651),
   AXIS("GunY", GUN1, gun_y[0], gun_up[0], gun_down[0], 80, 272, 465),
   SWITCH("Trigger", GUN1, gun_trigger[0]),
   SWITCH("Offscreen", GUN1, gun_offscreen[0]),
   DEFINITION("AutoTrigger", NULL, TRIGGER, GUN1, trigger[0], NO_INPUT, NO_INPUT, 0, 0, 1),
   SWITCH("GunPedal", GUN_PEDAL, gun_pedal),

   ANALOG("GunLeft2", GUN2, gun_left[1]),
   ANALOG("GunRight2", GUN2, gun_right[1]),
   ANALOG("GunUp2", GUN2, gun_up[1]),
   ANALOG("GunDown2", GUN2, gun_down[1]),
   AXIS("GunX2", GUN2, gun_x[1], gun_left[1], gun_right[1], 150, 400, 651),
   AXIS("GunY2", GUN2, gun_y[1], gun_up[1], gun_down[1], 80, 272, 465),
   SWITCH("Trigger2", GUN2, gun_trigger[1]),
   SWITCH("Offscreen2", GUN2, gun_offscreen[1]),
   DEFINITION("AutoTrigger2", NULL, TRIGGER, GUN2, trigger[1], NO_INPUT, NO_INPUT, 0, 0, 1),

   ANALOG("AnalogGunLeft", ANALOG_GUN1, analog_gun_left[0]),
   ANALOG("AnalogGunRight", ANALOG_GUN1, analog_gun_right[0]),
   ANALOG("AnalogGunUp", ANALOG_GUN1, analog_gun_up[0]),
   ANALOG("AnalogGunDown", ANALOG_GUN1, analog_gun_down[0]),
   AXIS("AnalogGunX", ANALOG_GUN1, analog_gun_x[0], analog_gun_left[0], analog_gun_right[0], 0, 0x80, 0xFF),
   AXIS("AnalogGunY", ANALOG_GUN1, analog_gun_y[0], analog_gun_up[0], analog_gun_down[0], 0xFF, 0x80, 0),
   SWITCH("AnalogTriggerLeft", ANALOG_GUN1, analog_trigger_left[0]),
   SWITCH("AnalogTriggerRight", ANALOG_GUN1, analog_trigger_right[0]),

   ANALOG("AnalogGunLeft2", ANALOG_GUN2, analog_gun_left[1]),
   ANALOG("AnalogGunRight2", ANALOG_GUN2, analog_gun_right[1]),
   ANALOG("AnalogGunUp2", ANALOG_GUN2, analog_gun_up[1]),
   ANALOG("AnalogGunDown2", ANALOG_GUN2, analog_gun_down[1]),
   AXIS("AnalogGunX2", ANALOG_GUN2, analog_gun_x[1], analog_gun_left[1], analog_gun_right[1], 0, 0x80, 0xFF),
   AXIS("AnalogGunY2", ANALOG_GUN2, analog_gun_y[1], analog_gun_up[1], analog_gun_down[1], 0xFF, 0x80, 0),
   SWITCH("AnalogTriggerLeft2", ANALOG_GUN2, analog_trigger_left[1]),
   SWITCH("AnalogTriggerRight2", ANALOG_GUN2, analog_trigger_right[1]),

   ANALOG("SkiLeft", SKI, ski_left),
   ANALOG("SkiRight", SKI, ski_right),
   ANALOG("SkiUp", SKI, ski_up),
   ANALOG("SkiDown", SKI, ski_down),
   AXIS("SkiX", SKI, ski_x, ski_left, ski_right, 0xFF, 0x80, 0),
   AXIS("SkiY", SKI, ski_y, ski_up, ski_down, 0, 0x80, 0xFF),
   SWITCH("SkiPollLeft", SKI, ski_poll_left),
   SWITCH("SkiPollRight", SKI, ski_poll_right),
   SWITCH("SkiSelect1", SKI, ski_select1),
   SWITCH("SkiSelect2", SKI, ski_select2),
   SWITCH("SkiSelect3", SKI, ski_select3),

   ANALOG("MagicalLeverUp1", MAGTRUCK, magical_lever_up1),
   ANALOG("MagicalLeverDown1", MAGTRUCK, magical_lever_down1),
   ANALOG("MagicalLeverUp2", MAGTRUCK, magical_lever_up2),
   ANALOG("MagicalLeverDown2", MAGTRUCK, magical_lever_down2),
   AXIS("MagicalLever1", MAGTRUCK, magical_lever1, magical_lever_up1, magical_lever_down1, 0xFF, 0x80, 0),
   AXIS("MagicalLever2", MAGTRUCK, magical_lever2, magical_lever_up2, magical_lever_down2, 0xFF, 0x80, 0),
   SWITCH("MagicalPedal1", MAGTRUCK, magical_pedal1),
   SWITCH("MagicalPedal2", MAGTRUCK, magical_pedal2),

   ANALOG("FishingRodLeft", FISHING, fishing_rod_left),
   ANALOG("FishingRodRight", FISHING, fishing_rod_right),
   ANALOG("FishingRodUp", FISHING, fishing_rod_up),
   ANALOG("FishingRodDown", FISHING, fishing_rod_down),
   ANALOG("FishingStickLeft", FISHING, fishing_stick_left),
   ANALOG("FishingStickRight", FISHING, fishing_stick_right),
   ANALOG("FishingStickUp", FISHING, fishing_stick_up),
   ANALOG("FishingStickDown", FISHING, fishing_stick_down),
   AXIS("FishingRodX", FISHING, fishing_rod_x, fishing_rod_left, fishing_rod_right, 0, 0x80, 0xFF),
   AXIS("FishingRodY", FISHING, fishing_rod_y, fishing_rod_up, fishing_rod_down, 0, 0x80, 0xFF),
   ANALOG("FishingReel", FISHING, fishing_reel),
   AXIS("FishingStickX", FISHING, fishing_stick_x, fishing_stick_left, fishing_stick_right, 0, 0x80, 0xFF),
   AXIS("FishingStickY", FISHING, fishing_stick_y, fishing_stick_up, fishing_stick_down, 0, 0x80, 0xFF),
   SWITCH("FishingCast", FISHING, fishing_cast),
   SWITCH("FishingSelect", FISHING, fishing_select),
   ANALOG("FishingTension", FISHING, fishing_tension),
};

#define NUM_DEFINITIONS (sizeof(definitions) / sizeof(definitions[0]))
#define INPUT_AT(inputs, index) (&((input_t*)(inputs))[index])

static const char *const axis_directions[] = { "", "_INV", "_POS", "_NEG" };
static const char *const pov_directions[]  = { "UP", "DOWN", "LEFT", "RIGHT" };
/* The names of the axes in settings */
static const char *const axis_ids[INPUT_JOY_AXES] = { "X", "Y", "Z", "RX", "RY", "RZ" };

/* Names of the axes and of halves of them, for joypads and mice */
struct axis_name
{
   const char *name;
   uint8_t     number;
   uint8_t     direction;
};

static const struct axis_name axis_names[] = {
   { "XAXIS",  INPUT_AXIS_X,  INPUT_DIRECTION_FULL },
   { "YAXIS",  INPUT_AXIS_Y,  INPUT_DIRECTION_FULL },
   { "ZAXIS",  INPUT_AXIS_Z,  INPUT_DIRECTION_FULL },
   { "RXAXIS", INPUT_AXIS_RX, INPUT_DIRECTION_FULL },
   { "RYAXIS", INPUT_AXIS_RY, INPUT_DIRECTION_FULL },
   { "RZAXIS", INPUT_AXIS_RZ, INPUT_DIRECTION_FULL },
   { "AXIS1",  INPUT_AXIS_X,  INPUT_DIRECTION_FULL },
   { "AXIS2",  INPUT_AXIS_Y,  INPUT_DIRECTION_FULL },
   { "AXIS3",  INPUT_AXIS_Z,  INPUT_DIRECTION_FULL },
   { "AXIS4",  INPUT_AXIS_RX, INPUT_DIRECTION_FULL },
   { "AXIS5",  INPUT_AXIS_RY, INPUT_DIRECTION_FULL },
   { "AXIS6",  INPUT_AXIS_RZ, INPUT_DIRECTION_FULL }
};

static const struct axis_name half_axis_names[] = {
   { "RIGHT",  INPUT_AXIS_X,  INPUT_DIRECTION_POSITIVE },
   { "LEFT",   INPUT_AXIS_X,  INPUT_DIRECTION_NEGATIVE },
   { "DOWN",   INPUT_AXIS_Y,  INPUT_DIRECTION_POSITIVE },
   { "UP",     INPUT_AXIS_Y,  INPUT_DIRECTION_NEGATIVE }
};

static int clamp(int value, int min, int max)
{
   return value < min ? min : value > max ? max : value;
}

/******************************************************************************
 Values
******************************************************************************/

/* A value of one range as one of another. Either may go down. Where the first has
 * its centre the other has too, exactly. */
static int scale(int value, int from_min, int from_off, int from_max,
      int to_min, int to_off, int to_max)
{
   double fraction;

   if (from_max == from_min)
      return to_off;
   if (from_max < from_min)
   {
      value    = -value;
      from_min = -from_min;
      from_off = -from_off;
      from_max = -from_max;
   }
   value = clamp(value, from_min, from_max);
   if (value == from_off)
      return to_off;
   if (value > from_off)
      fraction = (double)(value - from_off) / (double)(from_max - from_off);
   else
      fraction = (double)(value - from_off) / (double)(from_off - from_min);
   return to_off + (int)(fraction * (double)(fraction >= 0.0 ? to_max - to_off : to_off - to_min));
}

/* The value of an axis whose raw one is at an end if that is reached */
static int scale_axis(int value, int direction, bool positive, const int dead[2],
      const int end[2], int min, int off, int max)
{
   if (direction == INPUT_DIRECTION_POSITIVE)
      return scale(value, dead[0], dead[0], end[0], min, off, max);
   if (direction == INPUT_DIRECTION_NEGATIVE)
      return scale(value, dead[1], dead[1], end[1], min, off, max);
   if (direction == INPUT_DIRECTION_INVERTED)
   {
      const int swap = min;
      min            = max;
      max            = swap;
   }
   if (positive)
      return scale(value, dead[0], dead[0], end[0], min, off, max);
   return scale(value, end[1], dead[1], dead[1], min, off, max);
}

static int read_mouse_axis(const input_devices_t *d, const struct input_source *source,
      int min, int off, int max)
{
   int value = d->mouse_axes[source->device][source->number];
   int dead[2];
   int end[2];
   int pixels;

   if (source->number == INPUT_AXIS_Z)
   {
      /* the wheel */
      pixels = (int)(source->dead_zone * 100.0);
      end[1] = -100;
      end[0] = 100;
   }
   else
   {
      const int extent = source->number == INPUT_AXIS_X ? d->width : d->height;
      value -= (source->number == INPUT_AXIS_X ? d->x : d->y) + extent / 2;
      pixels = (int)(source->dead_zone * (double)extent);
      end[1] = -extent / 2;
      end[0] = end[1] + extent - 1;
   }
   if (!value)
      return off;
   dead[0] = value > 0 ? pixels / 2 : pixels - pixels / 2;
   dead[1] = -dead[0];
   return scale_axis(value, source->direction, value > 0, dead, end, min, off, max);
}

static int read_joy_axis(const input_devices_t *d, const struct input_source *source,
      int min, int off, int max)
{
   const int value = d->joy_axes[source->device][source->number];
   int dead[2];
   int end[2];

   if (value == source->off)
      return off;
   dead[0] = source->positive_dead;
   dead[1] = source->negative_dead;
   end[0]  = source->positive_end;
   end[1]  = source->negative_end;
   return scale_axis(value, source->direction, (value > source->off) != source->inverted,
         dead, end, min, off, max);
}

/* If a source is used, as a switch: two thirds of the way for an axis */
static bool read_switch(const input_devices_t *d, const struct input_source *source)
{
   switch (source->kind)
   {
      case INPUT_PART_KEY:
         return input_devices_key(source->codes);
      case INPUT_PART_MOUSE_BUTTON:
         return d->mouse_buttons[source->device][source->number] != 0;
      case INPUT_PART_JOY_BUTTON:
         return d->joy_buttons[source->device][source->number] != 0;
      case INPUT_PART_JOY_POV:
         return d->joy_buttons[source->device][INPUT_JOY_BUTTON_STICK + source->number] != 0;
      case INPUT_PART_JOY_AXIS:
         return read_joy_axis(d, source, 0, 0, 3) >= 2;
      default:
         break;
   }
   if (source->number == INPUT_AXIS_Z)
   {
      const int wheel = d->mouse_wheel[source->device];
      return source->direction == INPUT_DIRECTION_POSITIVE || source->direction == INPUT_DIRECTION_FULL
         ? wheel > 0 : wheel < 0;
   }
   return read_mouse_axis(d, source, 0, 0, 3) >= 2;
}

/* If a source is used, and how far. Has to be called once a poll for the time a
 * switch takes to get to its end. */
static bool read_analog(const input_devices_t *d, struct input_source *source,
      int min, int off, int max, int *value)
{
   int result;

   if (source->kind == INPUT_PART_JOY_AXIS)
      result = read_joy_axis(d, source, min, off, max);
   else if (source->kind == INPUT_PART_MOUSE_AXIS)
      result = read_mouse_axis(d, source, min, off, max);
   else
   {
      source->ramp = read_switch(d, source)
         ? clamp(source->ramp + source->ramp_up, 0, RAMP_MAX)
         : clamp(source->ramp - source->ramp_down, 0, RAMP_MAX);
      if (!source->ramp)
         return false;
      *value = scale(source->ramp, 0, 0, RAMP_MAX, min, off, max);
      return true;
   }
   if (result == off)
      return false;
   *value = result;
   return true;
}

static bool term_switch(const inputs_t *inputs, const struct input_term *term)
{
   const struct input_part *part     = &inputs->parts[term->part];
   const struct input_source *source = &inputs->sources[part->first_source];
   unsigned i;
   for (i = 0; i < part->num_sources; i++)
      if (read_switch(&inputs->devices, &source[i]))
         return !term->negated;
   return term->negated;
}

static bool term_analog(inputs_t *inputs, const struct input_term *term,
      int min, int off, int max, int *value)
{
   const struct input_part *part = &inputs->parts[term->part];
   struct input_source *source   = &inputs->sources[part->first_source];
   int result                    = 0;
   unsigned i;
   for (i = 0; i < part->num_sources; i++)
   {
      if (read_analog(&inputs->devices, &source[i], min, off, max, &result))
      {
         if (term->negated)
            return false;
         *value = result;
         return true;
      }
   }
   if (term->negated)
      *value = max;
   return term->negated;
}

/* If what an input is mapped to is used */
static bool input_switch(const inputs_t *inputs, const input_t *input)
{
   const struct input_term *term = &inputs->terms[input->first_term];
   const struct input_term *end  = term + input->num_terms;
   while (term < end)
   {
      bool used = true;
      do
      {
         used = used && term_switch(inputs, term);
      } while (!term++->last);
      if (used)
         return true;
   }
   return false;
}

/* And how far. Of things that have to be used together, the first one that is no
 * switch says. */
static bool input_analog(inputs_t *inputs, const input_t *input, int min, int off, int max,
      int *value)
{
   const struct input_term *first = &inputs->terms[input->first_term];
   const struct input_term *end   = first + input->num_terms;

   while (first < end)
   {
      const struct input_term *last = first;
      const struct input_term *term;
      bool used    = true;
      bool has_all = true;     /* all are switches */

      while (!last->last)
         last++;
      for (term = first; used && term <= last; term++)
      {
         if (term->type == INPUT_TYPE_SWITCH)
            used    = term_analog(inputs, term, min, off, max, value);
         else
            has_all = false;
      }
      if (used && !has_all)
      {
         used = false;
         for (term = first; !used && term <= last; term++)
            if (term->type != INPUT_TYPE_SWITCH)
               used = term_analog(inputs, term, min, off, max, value);
      }
      if (used)
         return true;
      first = last + 1;
   }
   return false;
}

/******************************************************************************
 Inputs
******************************************************************************/

static bool is_configurable(const struct input_definition *definition)
{
   return definition->games != GAME_INPUT_UI
      && definition->kind != INPUT_KIND_GEAR_SHIFT && definition->kind != INPUT_KIND_TRIGGER;
}

/* How far a half of an axis is on its way */
static double half_axis(const input_t *half)
{
   return (double)half->value / 255.0;
}

static uint16_t poll_axis(inputs_t *inputs, const struct input_definition *definition,
      const input_t *input)
{
   const input_t *negative = INPUT_AT(inputs, definition->negative);
   const input_t *positive = INPUT_AT(inputs, definition->positive);
   const int min           = definition->min;
   const int off           = definition->off;
   const int max           = definition->max;
   int value               = off;

   /* Its halves go before what the axis is mapped to */
   if (negative->value || positive->value)
      value = off + (int)(half_axis(positive) * (double)(max - off))
                  - (int)(half_axis(negative) * (double)(off - min));
   else if (!input_analog(inputs, input, min, off, max, &value))
      value = off;
   return (uint16_t)value;
}

/* The gears stay until there is another, lower ones first. 0 is neutral. */
static uint16_t poll_gears(const inputs_t *inputs, int gear)
{
   int i;
   if (INPUT_PRESSED(inputs->gear_shift_neutral))
      gear = 0;
   else
   {
      for (i = 0; i < 4; i++)
      {
         if (INPUT_PRESSED(inputs->gear_shift[i]))
         {
            gear = i + 1;
            break;
         }
      }
   }
   if (INPUT_PRESSED(inputs->gear_shift_up))
      gear++;
   else if (INPUT_PRESSED(inputs->gear_shift_down))
      gear--;
   return (uint16_t)clamp(gear, 0, 4);
}

/*
 * A shot off the screen reloads, which takes the gun being off it first and the
 * trigger then. The trigger can come by itself, so that one button is enough.
 */
static uint16_t poll_trigger(inputs_t *inputs, unsigned player)
{
   const input_t *trigger   = &inputs->gun_trigger[player];
   const input_t *offscreen = &inputs->gun_offscreen[player];

   if (!inputs->auto_trigger[player])
   {
      inputs->trigger_offscreen[player] = offscreen->value;
      return trigger->value;
   }
   if (inputs->offscreen_count[player])
   {
      inputs->trigger_offscreen[player] = 1;
      return inputs->offscreen_count[player]-- < 5;
   }
   inputs->trigger_offscreen[player]    = INPUT_PRESSED(*offscreen);
   if (inputs->trigger_offscreen[player])
      inputs->offscreen_count[player]   = 10;
   return trigger->value;
}

bool inputs_poll(inputs_t *inputs, uint32_t game_inputs, unsigned x, unsigned y,
      unsigned width, unsigned height)
{
   size_t i;

   inputs->devices.joypads = game_inputs & GAME_INPUT_PLAYERS6 ? 6 : game_inputs & GAME_INPUT_PLAYERS4 ? 4 : 2;
   if (!input_devices_poll(&inputs->devices, x, y, width, height))
      return false;

   for (i = 0; i < NUM_DEFINITIONS; i++)
   {
      const struct input_definition *definition = &definitions[i];
      input_t *input                            = INPUT_AT(inputs, definition->index);
      uint16_t value                            = 0;

      if (definition->games != GAME_INPUT_UI && !(definition->games & game_inputs))
         continue;
      switch (definition->kind)
      {
         case INPUT_KIND_SWITCH:
            value = input_switch(inputs, input);
            break;
         case INPUT_KIND_ANALOG:
         {
            int analog = 0;
            if (input_analog(inputs, input, 0, 0, definition->max, &analog))
               value = (uint16_t)analog;
            break;
         }
         case INPUT_KIND_AXIS:
            value = poll_axis(inputs, definition, input);
            break;
         case INPUT_KIND_GEAR_SHIFT:
            value = poll_gears(inputs, input->value);
            break;
         default:
            value = poll_trigger(inputs, input == &inputs->trigger[1]);
            break;
      }
      input->previous = input->value;
      input->value    = value;
   }
   return true;
}

/******************************************************************************
 Save States
******************************************************************************/

#define STATE_SOURCES 1024       /* of which there is a ramp */

static void transfer_input(input_t *input, blockfile_t *file)
{
   blockfile_transfer(file, &input->value, sizeof(input->value));
   blockfile_transfer(file, &input->previous, sizeof(input->previous));
}

/* The cursors, and which of the devices has them. What the devices did last is there for the
 * next poll to tell whether they have moved. */
static void transfer_devices(input_devices_t *d, blockfile_t *file)
{
   unsigned i;

   blockfile_transfer(file, d->mouse_x, sizeof(d->mouse_x));
   blockfile_transfer(file, d->mouse_y, sizeof(d->mouse_y));
   blockfile_transfer(file, d->gun_x, sizeof(d->gun_x));
   blockfile_transfer(file, d->gun_y, sizeof(d->gun_y));
   blockfile_transfer(file, &d->yoke_x, sizeof(d->yoke_x));
   blockfile_transfer(file, &d->yoke_y, sizeof(d->yoke_y));
   blockfile_transfer(file, &d->yoke_source, sizeof(d->yoke_source));
   blockfile_transfer(file, d->lightgun_x, sizeof(d->lightgun_x));
   blockfile_transfer(file, d->lightgun_y, sizeof(d->lightgun_y));
   for (i = 0; i < 2; i++)
      blockfile_transfer(file, &d->mouse_axes[INPUT_PORT_MOUSE + i][INPUT_AXIS_Z], sizeof(int16_t));
   blockfile_transfer_bool(file, &d->centred);
   blockfile_transfer_bool(file, &d->lightgun_known);
   blockfile_transfer_bool(file, &d->port2_mouse);
   blockfile_transfer_bool(file, &d->port2_lightgun);
}

/* Inputs that have a block of their own, for states from before there were any to be loaded */
#define MORE_PLAYERS (GAME_INPUT_PLAYERS4 | GAME_INPUT_PLAYERS6)
#define LATER_INPUTS (GAME_INPUT_VEHICLE2 | GAME_INPUT_THROTTLE2 | MORE_PLAYERS)

static const struct { const char *name; uint32_t games; } later_blocks[] =
{
   { INPUTS_WHEEL2_BLOCK,  GAME_INPUT_VEHICLE2 },
   { INPUTS_LEVER2_BLOCK,  GAME_INPUT_THROTTLE2 },
   { INPUTS_PLAYERS_BLOCK, MORE_PLAYERS }
};

void inputs_save_state(const inputs_t *inputs, blockfile_t *file)
{
   const input_devices_t *d   = &inputs->devices;
   const uint32_t num_sources = (uint32_t)inputs->num_sources;
   input_devices_t devices;
   int32_t picture[4];
   size_t i, k;

   blockfile_new_block(file, INPUTS_STATE_BLOCK, "Src/Inputs/Inputs.c");
   for (i = 0; i < NUM_DEFINITIONS; i++)
   {
      input_t input = *INPUT_AT((inputs_t *)inputs, definitions[i].index);
      if (definitions[i].games != GAME_INPUT_UI && !(definitions[i].games & LATER_INPUTS))
         transfer_input(&input, file);
   }
   blockfile_write(file, inputs->trigger_offscreen, sizeof(inputs->trigger_offscreen));
   blockfile_write(file, inputs->offscreen_count, sizeof(inputs->offscreen_count));
   blockfile_write(file, &num_sources, sizeof(num_sources));
   for (i = 0; i < STATE_SOURCES; i++)
   {
      const uint16_t ramp = (uint16_t)(i < num_sources ? inputs->sources[i].ramp : 0);
      blockfile_write(file, &ramp, sizeof(ramp));
   }
   picture[0] = d->x;
   picture[1] = d->y;
   picture[2] = d->width;
   picture[3] = d->height;
   blockfile_write(file, picture, sizeof(picture));
   devices = *d;
   transfer_devices(&devices, file);
   for (k = 0; k < ARRAY_SIZE(later_blocks); k++)
   {
      blockfile_new_block(file, later_blocks[k].name, "Src/Inputs/Inputs.c");
      for (i = 0; i < NUM_DEFINITIONS; i++)
      {
         input_t input = *INPUT_AT((inputs_t *)inputs, definitions[i].index);
         if (definitions[i].games != GAME_INPUT_UI && (definitions[i].games & later_blocks[k].games))
            transfer_input(&input, file);
      }
   }
}

void inputs_load_state(inputs_t *inputs, blockfile_t *file)
{
   input_devices_t *d   = &inputs->devices;
   uint32_t num_sources = 0;
   input_devices_t devices;
   int32_t picture[4];
   size_t i, k;

   for (k = 0; k < ARRAY_SIZE(later_blocks); k++)
      if (blockfile_find_block(file, later_blocks[k].name))
         for (i = 0; i < NUM_DEFINITIONS; i++)
            if (definitions[i].games != GAME_INPUT_UI && (definitions[i].games & later_blocks[k].games))
               transfer_input(INPUT_AT(inputs, definitions[i].index), file);
   if (!blockfile_find_block(file, INPUTS_STATE_BLOCK))
      return;
   for (i = 0; i < NUM_DEFINITIONS; i++)
      if (definitions[i].games != GAME_INPUT_UI && !(definitions[i].games & LATER_INPUTS))
         transfer_input(INPUT_AT(inputs, definitions[i].index), file);
   blockfile_read(file, inputs->trigger_offscreen, sizeof(inputs->trigger_offscreen));
   blockfile_read(file, inputs->offscreen_count, sizeof(inputs->offscreen_count));
   blockfile_read(file, &num_sources, sizeof(num_sources));
   for (i = 0; i < STATE_SOURCES; i++)
   {
      uint16_t ramp = 0;
      blockfile_read(file, &ramp, sizeof(ramp));
      /* With another mapping they are of something else */
      if (num_sources == inputs->num_sources && i < num_sources)
         inputs->sources[i].ramp = clamp(ramp, 0, RAMP_MAX);
   }

   /* What R3 was when it was pressed */
   for (i = 0; i < 2; i++)
   {
      d->joy_buttons[i][INPUT_JOY_BUTTON_SERVICE]     = inputs->test[i].value != 0;
      d->joy_buttons[i][INPUT_JOY_BUTTON_SERVICE + 1] = !inputs->test[i].value && inputs->service[i].value;
   }

   /* The cursors are in pixels. In a picture of another size they stay where they are. */
   if (!blockfile_read(file, picture, sizeof(picture)))
      return;
   devices = *d;
   transfer_devices(&devices, file);
   if (file->error || (d->centred && (picture[0] != d->x || picture[1] != d->y
               || picture[2] != d->width || picture[3] != d->height)))
      return;
   devices.x      = picture[0];
   devices.y      = picture[1];
   devices.width  = picture[2];
   devices.height = picture[3];
   *d             = devices;
}

void inputs_effect(inputs_t *inputs, const input_t *input, int effect, float force)
{
   unsigned i;
   for (i = 0; i < input->num_terms; i++)
   {
      const struct input_term *term = &inputs->terms[input->first_term + i];
      const struct input_part *part = &inputs->parts[term->part];
      unsigned j;
      if (part->kind != INPUT_PART_JOY_AXIS || term->negated)
         continue;
      for (j = 0; j < part->num_sources; j++)
         input_devices_effect(&inputs->devices,
               inputs->sources[part->first_source + j].device, effect, force);
   }
}

/******************************************************************************
 Mappings
******************************************************************************/

/* Room for one more at the end of an array that grows by doubling */
static bool reserve(void **data, size_t count, size_t size)
{
   void *grown;
   if (count && (count & (count - 1)))
      return true;
   if (count > 0x7FFF)
      return false;
   grown = realloc(*data, (count ? count * 2 : 1) * size);
   if (!grown)
      return false;
   *data = grown;
   return true;
}

/* A setting of a device: InputJoy1XDeadZone goes before InputJoyXDeadZone */
static int device_setting(const config_t *config, const char *devices, unsigned device,
      const char *axis, const char *name, int value)
{
   char key[64];
   snprintf(key, sizeof(key), "Input%s%s%s", devices, axis, name);
   value = config_get_int(config, key, value);
   snprintf(key, sizeof(key), "Input%s%u%s%s", devices, device + 1, axis, name);
   return config_get_int(config, key, value);
}

static bool add_source(inputs_t *inputs, const config_t *config, const struct input_part *part,
      unsigned device)
{
   struct input_source *source;
   int sensitivity = config_get_int(config, "InputDigitalSensitivity", 25);
   int decay       = config_get_int(config, "InputDigitalDecaySpeed", 50);
   const char *axis;

   if (!reserve((void**)&inputs->sources, inputs->num_sources, sizeof(*inputs->sources)))
      return false;
   source = &inputs->sources[inputs->num_sources++];
   memset(source, 0, sizeof(*source));
   source->kind      = part->kind;
   source->device    = (uint8_t)device;
   source->number    = part->number;
   source->direction = part->direction;
   source->codes[0]  = part->codes[0];
   source->codes[1]  = part->codes[1];

   switch (part->kind)
   {
      case INPUT_PART_MOUSE_AXIS:
         axis              = axis_ids[part->number];
         source->dead_zone = (double)clamp(device_setting(config, "Mouse", device, axis,
                  "DeadZone", 0), 0, 99) / 100.0;
         break;
      case INPUT_PART_JOY_AXIS:
      {
         int min;
         int max;
         int dead;
         double dead_zone;
         double saturation;
         axis        = axis_ids[part->number];
         min         = device_setting(config, "Joy", device, axis, "MinVal", -32768);
         max         = device_setting(config, "Joy", device, axis, "MaxVal", 32767);
         dead        = device_setting(config, "Joy", device, axis, "DeadZone", 3);
         dead        = clamp(dead, 0, 199);
         dead_zone   = (double)clamp(dead, 0, 99) / 100.0;
         saturation  = (double)clamp(device_setting(config, "Joy", device, axis,
                  "Saturation", 100), dead + 1, 200) / 100.0;
         source->off           = device_setting(config, "Joy", device, axis, "OffVal", 0);
         source->inverted      = max < min;
         source->positive_dead = source->off + (int)(dead_zone * (max - source->off));
         source->negative_dead = source->off + (int)(dead_zone * (min - source->off));
         source->positive_end  = source->off + (int)(saturation * (max - source->off));
         source->negative_end  = source->off + (int)(saturation * (min - source->off));
         break;
      }
      case INPUT_PART_KEY:
         sensitivity = device_setting(config, "Key", device, "", "Sensitivity", sensitivity);
         decay       = device_setting(config, "Key", device, "", "DecaySpeed", decay);
         /* fall-through */
      default:
         sensitivity       = clamp(sensitivity, 1, 100);
         source->ramp_up   = 100 * sensitivity;
         source->ramp_down = clamp(decay, 1, 200) * sensitivity;
         break;
   }
   return true;
}

/* The part a mapping names, which inputs that have the same share. Below 0 if
 * there is no memory. */
static int find_part(inputs_t *inputs, const config_t *config, const struct input_part *wanted)
{
   struct input_part *part = inputs->parts;
   unsigned num_devices    = INPUT_NUM_JOYS;
   int first;
   int end;
   size_t i;

   for (i = 0; i < inputs->num_parts; i++, part++)
      if (     part->kind == wanted->kind && part->device == wanted->device
            && part->number == wanted->number && part->direction == wanted->direction
            && part->type == wanted->type
            && part->codes[0] == wanted->codes[0] && part->codes[1] == wanted->codes[1])
         return (int)i;
   if (!reserve((void**)&inputs->parts, inputs->num_parts, sizeof(*inputs->parts)))
      return -1;

   if (wanted->kind == INPUT_PART_KEY)
      num_devices = 1;
   else if (wanted->kind == INPUT_PART_MOUSE_AXIS || wanted->kind == INPUT_PART_MOUSE_BUTTON)
      num_devices = INPUT_NUM_MICE;
   first = wanted->device == ANY_DEVICE ? 0 : wanted->device;
   end   = wanted->device == ANY_DEVICE ? (int)num_devices : wanted->device + 1;
   if (wanted->type == INPUT_TYPE_EMPTY || end > (int)num_devices)
      end = first;

   part               = &inputs->parts[inputs->num_parts];
   *part              = *wanted;
   part->first_source = (uint16_t)inputs->num_sources;
   part->num_sources  = (uint16_t)(end - first);
   for (; first < end; first++)
      if (!add_source(inputs, config, part, (unsigned)first))
         return -1;
   return (int)inputs->num_parts++;
}

/* The number of "KEY2_", "JOY_" and the like at the start of a name, counted from
 * 0, and the rest of the name. NULL if it starts otherwise. */
static const char *parse_device(const char *name, const char *device, int8_t *number)
{
   int value = 0;
   for (; *device; device++, name++)
      if (toupper((unsigned char)*name) != *device)
         return NULL;
   *number = ANY_DEVICE;
   if (isdigit((unsigned char)*name))
   {
      for (; isdigit((unsigned char)*name); name++)
         value = clamp(value * 10 + *name - '0', 0, 100);
      *number = (int8_t)(value - 1);
   }
   return name[0] == '_' && name[1] ? name + 1 : NULL;
}

static bool parse_axis(const char *name, unsigned num_axes, struct input_part *part)
{
   size_t i;
   size_t j;
   for (i = 0; i < sizeof(axis_names) / sizeof(axis_names[0]); i++)
   {
      const size_t length = strlen(axis_names[i].name);
      if (axis_names[i].number >= num_axes || strncasecmp(name, axis_names[i].name, length))
         continue;
      for (j = 0; j < 4; j++)
      {
         if (!strcasecmp(name + length, axis_directions[j]))
         {
            part->number    = axis_names[i].number;
            part->direction = (uint8_t)j;
            return true;
         }
      }
   }
   for (i = 0; i < sizeof(half_axis_names) / sizeof(half_axis_names[0]); i++)
   {
      if (!strcasecmp(name, half_axis_names[i].name))
      {
         part->number    = half_axis_names[i].number;
         part->direction = half_axis_names[i].direction;
         return true;
      }
   }
   return false;
}

/* The number of BUTTON1 and the like, counted from 0. Below 0 if it is no button. */
static int parse_button(const char *name, int num_buttons)
{
   int value;
   if (strncasecmp(name, "BUTTON", 6) || name[6] < '1' || name[6] > '9')
      return -1;
   value = name[6] - '0';
   if (isdigit((unsigned char)name[7]))
   {
      value = value * 10 + name[7] - '0';
      name++;
   }
   return !name[7] && value <= num_buttons ? value - 1 : -1;
}

static bool parse_mouse(const char *name, struct input_part *part)
{
   static const char *const buttons[] = {
      "LEFT_BUTTON", "MIDDLE_BUTTON", "RIGHT_BUTTON", "BUTTONX1", "BUTTONX2"
   };
   int button = parse_button(name, INPUT_MOUSE_BUTTONS);
   int i;

   part->kind = INPUT_PART_MOUSE_AXIS;
   if (parse_axis(name, INPUT_MOUSE_AXES, part))
      return true;
   if (!strcasecmp(name, "WHEEL_UP") || !strcasecmp(name, "WHEEL_DOWN"))
   {
      part->number    = INPUT_AXIS_Z;
      part->direction = (uint8_t)(strlen(name) == 8
         ? INPUT_DIRECTION_POSITIVE : INPUT_DIRECTION_NEGATIVE);
      return true;
   }
   for (i = 0; button < 0 && i < INPUT_MOUSE_BUTTONS; i++)
      if (!strcasecmp(name, buttons[i]))
         button = i;
   part->kind   = INPUT_PART_MOUSE_BUTTON;
   part->number = (uint8_t)button;
   return button >= 0;
}

/* Parts there are names for that no joypad has are never used, but no mistake */
static bool parse_joy(const char *name, struct input_part *part)
{
   const int button = parse_button(name, INPUT_JOY_BUTTONS);
   int i;

   if (button >= 0)
   {
      part->kind   = INPUT_PART_JOY_BUTTON;
      part->number = (uint8_t)button;
      return true;
   }
   part->kind = INPUT_PART_JOY_AXIS;
   if (parse_axis(name, INPUT_JOY_AXES, part))
      return true;
   for (i = 0; i < 4; i++)
   {
      if (     (!strncasecmp(name, "SLIDER", 6) && (name[6] == '1' || name[6] == '2')
                  && !strcasecmp(name + 7, axis_directions[i]))
            || (!strncasecmp(name, "AXIS", 4) && (name[4] == '7' || name[4] == '8')
                  && !strcasecmp(name + 5, axis_directions[i])))
      {
         part->direction = (uint8_t)i;
         part->number    = INPUT_JOY_AXES;
         return true;
      }
      if (     !strncasecmp(name, "POV", 3) && name[3] >= '1' && name[3] <= '4'
            && name[4] == '_' && !strcasecmp(name + 5, pov_directions[i]))
      {
         part->kind   = INPUT_PART_JOY_POV;
         part->number = (uint8_t)(i + (name[3] - '1') * 4);
         return true;
      }
   }
   return false;
}

static uint8_t part_type(const struct input_part *part)
{
   const bool full = part->direction == INPUT_DIRECTION_FULL
      || part->direction == INPUT_DIRECTION_INVERTED;
   switch (part->kind)
   {
      case INPUT_PART_KEY:
         return part->device > 0 || !part->codes[0] ? INPUT_TYPE_EMPTY : INPUT_TYPE_SWITCH;
      case INPUT_PART_MOUSE_AXIS:
         if (part->device < INPUT_NUM_MICE)
            return full ? INPUT_TYPE_FULL_AXIS : INPUT_TYPE_HALF_AXIS;
         break;
      case INPUT_PART_MOUSE_BUTTON:
         if (part->device < INPUT_NUM_MICE)
            return INPUT_TYPE_SWITCH;
         break;
      case INPUT_PART_JOY_AXIS:
         if (part->device < INPUT_NUM_JOYS && part->number < INPUT_JOY_AXES)
            return full ? INPUT_TYPE_FULL_AXIS : INPUT_TYPE_HALF_AXIS;
         break;
      case INPUT_PART_JOY_POV:
         if (part->device < INPUT_NUM_JOYS && part->number < 4)
            return INPUT_TYPE_SWITCH;
         break;
      default:
         if (part->device < INPUT_NUM_JOYS)
            return INPUT_TYPE_SWITCH;
         break;
   }
   return INPUT_TYPE_EMPTY;
}

/* What one name of a mapping is. False if it is nothing. */
static bool parse_part(const char *name, struct input_part *part)
{
   const char *rest;

   memset(part, 0, sizeof(*part));
   part->device = ANY_DEVICE;
   rest         = parse_device(name, "KEY", &part->device);
   if (rest && input_devices_find_key(rest, part->codes))
      return true;
   rest         = parse_device(name, "MOUSE", &part->device);
   if (rest && parse_mouse(rest, part))
      return true;
   memset(part, 0, sizeof(*part));
   rest         = parse_device(name, "JOY", &part->device);
   if (rest && parse_joy(rest, part))
      return true;
   /* A key without KEY_, as old versions had them */
   memset(part, 0, sizeof(*part));
   part->device = ANY_DEVICE;
   return input_devices_find_key(name, part->codes);
}

static bool is_separator(char c)
{
   return isspace((unsigned char)c) || c == '"';
}

/*
 * Adds the terms of a list with commas, or of what is between two: a list with
 * pluses. What makes no sense is left out, as is what does not fit: an axis can
 * only be a whole axis, and anything else can not. False if nothing is left.
 */
static bool parse_mapping(inputs_t *inputs, const config_t *config, input_t *input,
      const char *mapping, bool is_axis)
{
   const char *p = mapping;

   input->first_term = (uint16_t)inputs->num_terms;
   while (*p)
   {
      const size_t first = inputs->num_terms;
      bool more          = true;
      while (more)
      {
         struct input_part part;
         char name[MAX_MAPPING];
         size_t length = strcspn(p, ",+");
         size_t size   = length;
         const char *s = p;
         bool negated  = false;

         p   += length;
         more = *p == '+';
         if (*p)
            p++;

         while (size && (is_separator(*s) || *s == '!'))
         {
            if (*s == '!')
               negated = !negated;
            s++;
            size--;
         }
         while (size && is_separator(s[size - 1]))
            size--;
         if (!size || size >= sizeof(name))
            continue;
         memcpy(name, s, size);
         name[size] = '\0';

         if (parse_part(name, &part))
         {
            struct input_term *term;
            int index;
            part.type = part_type(&part);
            /* What is never used is always not used */
            if (part.type == INPUT_TYPE_EMPTY && negated)
               continue;
            if (part.type != INPUT_TYPE_EMPTY && is_axis != (part.type == INPUT_TYPE_FULL_AXIS))
               continue;
            index = find_part(inputs, config, &part);
            if (index < 0
                  || !reserve((void**)&inputs->terms, inputs->num_terms, sizeof(*inputs->terms)))
               return false;
            term          = &inputs->terms[inputs->num_terms++];
            term->part    = (uint16_t)index;
            term->type    = part.type;
            term->negated = negated;
            term->last    = false;
         }
      }
      if (inputs->num_terms > first)
         inputs->terms[inputs->num_terms - 1].last = true;
   }
   input->num_terms = (uint16_t)(inputs->num_terms - input->first_term);
   return input->num_terms != 0;
}

void inputs_load(inputs_t *inputs, const config_t *config)
{
   size_t i;

   inputs->num_terms   = 0;
   inputs->num_parts   = 0;
   inputs->num_sources = 0;
   for (i = 0; i < NUM_DEFINITIONS; i++)
   {
      const struct input_definition *definition = &definitions[i];
      input_t *input                            = INPUT_AT(inputs, definition->index);
      const char *mapping                       = definition->mapping;
      char key[64];

      input->first_term = 0;
      input->num_terms  = 0;
      snprintf(key, sizeof(key), "Input%s", definition->id);
      if (is_configurable(definition))
         mapping = config_get(config, key, NULL);
      else if (definition->kind == INPUT_KIND_TRIGGER)
         inputs->auto_trigger[input == &inputs->trigger[1]] = config_get_bool(config, key, false);
      if (!mapping || !*mapping || !strcasecmp(mapping, "NONE"))
         continue;
      if (!parse_mapping(inputs, config, input, mapping, definition->kind == INPUT_KIND_AXIS))
      {
         input->num_terms = 0;
         ErrorLog("Unable to map input %s to [%s].", definition->id, mapping);
      }
   }
}

void inputs_init(inputs_t *inputs)
{
   size_t i;
   memset(inputs, 0, sizeof(*inputs));
   for (i = 0; i < NUM_DEFINITIONS; i++)
   {
      input_t *input  = INPUT_AT(inputs, definitions[i].index);
      input->value    = definitions[i].off;
      input->previous = definitions[i].off;
   }
   input_devices_init(&inputs->devices);
}

void inputs_free(inputs_t *inputs)
{
   free(inputs->terms);
   free(inputs->parts);
   free(inputs->sources);
   memset(inputs, 0, sizeof(*inputs));
}
