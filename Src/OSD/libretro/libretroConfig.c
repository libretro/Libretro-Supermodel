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
 * libretroConfig.c
 *
 * The settings the core starts out with, and the control layouts that go over
 * those of Supermodel.ini.
 */

#include <stddef.h>

#include "libretroConfig.h"
#include "CoreOptionsTypes.h"
#include "Game.h"

static const config_default_t defaults[] = {
   { "InitStateFile", "" },
   { "PowerPCFrequency", "0" },
   { "MultiThreaded", "1" },
   { "GPUMultiThreaded", "1" },

   /* Sound */
   { "EmulateSound", "1" },
   { "Balance", "0" },
   { "BalanceLeftRight", "0" },
   { "BalanceFrontRear", "0" },
   { "EmulateDSB", "1" },
   { "SoundVolume", "100" },
   { "MusicVolume", "100" },
   { "ForceFeedback", "0" },

   /* Video */
   { "QuadRendering", "0" },
   { "EdgeAntiAliasing", "0" },
   { "XResolution", "496" },
   { "YResolution", "384" },
   { "Supersampling", "1" },
   { "CRTcolors", "0" },
   { "UpscaleMode", "2" },
   { "WideScreen", "0" },
   { "WideBackground", "0" },
   { "Throttle", "1" },
   { "ShowFrameRate", "0" },
   { "Crosshairs", "0" },
   { "CrosshairStyle", "vector" },
   { "NoWhiteFlash", "0" },
   { "FlipStereo", "0" },
   { "Network", "0" },
   { "NetworkCabinets", "1" },
   { "DumpTextures", "0" },

   /* Input sensitivity */
   { "InputDigitalSensitivity", "25" },
   { "InputDigitalDecaySpeed", "50" },

   { "InputMouseXDeadZone", "0" },
   { "InputMouseYDeadZone", "0" },
   { "InputMouseZDeadZone", "0" },

   /* Common */
   { "InputStart1", "KEY_1,JOY1_BUTTON9" },
   { "InputStart2", "KEY_2,JOY2_BUTTON9" },
   { "InputCoin1", "KEY_3,JOY1_BUTTON10" },
   { "InputCoin2", "KEY_4,JOY2_BUTTON10" },
   { "InputServiceA", "KEY_5,JOY1_BUTTON21" },
   { "InputServiceB", "KEY_7,JOY1_BUTTON23" },
   { "InputTestA", "KEY_6,JOY1_BUTTON22" },
   { "InputTestB", "KEY_8,JOY1_BUTTON24" },

   /* 4-way digital joysticks */
   { "InputJoyUp", "KEY_UP,JOY1_UP" },
   { "InputJoyDown", "KEY_DOWN,JOY1_DOWN" },
   { "InputJoyLeft", "KEY_LEFT,JOY1_LEFT" },
   { "InputJoyRight", "KEY_RIGHT,JOY1_RIGHT" },
   { "InputJoyUp2", "JOY2_UP" },
   { "InputJoyDown2", "JOY2_DOWN" },
   { "InputJoyLeft2", "JOY2_LEFT" },
   { "InputJoyRight2", "JOY2_RIGHT" },

   /* Fighting game buttons */
   { "InputPunch", "JOY1_BUTTON1" },
   { "InputKick", "JOY1_BUTTON2" },
   { "InputGuard", "JOY1_BUTTON3" },
   { "InputEscape", "JOY1_BUTTON4" },
   { "InputPunch2", "JOY2_BUTTON1" },
   { "InputKick2", "JOY2_BUTTON2" },
   { "InputGuard2", "JOY2_BUTTON3" },
   { "InputEscape2", "JOY2_BUTTON4" },

   /* Players 3 to 6 */
   { "InputStart3", "JOY3_BUTTON9" },
   { "InputCoin3", "JOY3_BUTTON10" },
   { "InputJoyUp3", "JOY3_UP" },
   { "InputJoyDown3", "JOY3_DOWN" },
   { "InputJoyLeft3", "JOY3_LEFT" },
   { "InputJoyRight3", "JOY3_RIGHT" },
   { "InputPunch3", "JOY3_BUTTON1" },
   { "InputKick3", "JOY3_BUTTON2" },
   { "InputGuard3", "JOY3_BUTTON3" },
   { "InputEscape3", "JOY3_BUTTON4" },
   { "InputStart4", "JOY4_BUTTON9" },
   { "InputCoin4", "JOY4_BUTTON10" },
   { "InputJoyUp4", "JOY4_UP" },
   { "InputJoyDown4", "JOY4_DOWN" },
   { "InputJoyLeft4", "JOY4_LEFT" },
   { "InputJoyRight4", "JOY4_RIGHT" },
   { "InputPunch4", "JOY4_BUTTON1" },
   { "InputKick4", "JOY4_BUTTON2" },
   { "InputGuard4", "JOY4_BUTTON3" },
   { "InputEscape4", "JOY4_BUTTON4" },
   { "InputStart5", "JOY5_BUTTON9" },
   { "InputCoin5", "JOY5_BUTTON10" },
   { "InputJoyUp5", "JOY5_UP" },
   { "InputJoyDown5", "JOY5_DOWN" },
   { "InputJoyLeft5", "JOY5_LEFT" },
   { "InputJoyRight5", "JOY5_RIGHT" },
   { "InputPunch5", "JOY5_BUTTON1" },
   { "InputKick5", "JOY5_BUTTON2" },
   { "InputGuard5", "JOY5_BUTTON3" },
   { "InputEscape5", "JOY5_BUTTON4" },
   { "InputStart6", "JOY6_BUTTON9" },
   { "InputCoin6", "JOY6_BUTTON10" },
   { "InputJoyUp6", "JOY6_UP" },
   { "InputJoyDown6", "JOY6_DOWN" },
   { "InputJoyLeft6", "JOY6_LEFT" },
   { "InputJoyRight6", "JOY6_RIGHT" },
   { "InputPunch6", "JOY6_BUTTON1" },
   { "InputKick6", "JOY6_BUTTON2" },
   { "InputGuard6", "JOY6_BUTTON3" },
   { "InputEscape6", "JOY6_BUTTON4" },

   /* Spikeout buttons */
   { "InputShift", "JOY1_BUTTON1" },
   { "InputBeat", "JOY1_BUTTON2" },
   { "InputCharge", "JOY1_BUTTON3" },
   { "InputJump", "JOY1_BUTTON4" },

   /* Virtua Striker buttons */
   { "InputShortPass", "JOY1_BUTTON1" },
   { "InputLongPass", "JOY1_BUTTON2" },
   { "InputShoot", "JOY1_BUTTON3" },
   { "InputShortPass2", "JOY2_BUTTON1" },
   { "InputLongPass2", "JOY2_BUTTON2" },
   { "InputShoot2", "JOY2_BUTTON3" },

   /* Steering wheel */
   { "InputSteeringLeft", "KEY_LEFT" },
   { "InputSteeringRight", "KEY_RIGHT" },
   { "InputSteering", "JOY1_XAXIS" },

   /* Pedals */
   { "InputAccelerator", "KEY_UP,JOY1_UP" },
   { "InputBrake", "KEY_DOWN,JOY1_DOWN" },

   /* Up/down shifter manual transmission (all racers) */
   { "InputGearShiftUp", "NONE" },
   { "InputGearShiftDown", "NONE" },

   /* 4-Speed manual transmission (Daytona 2, Sega Rally 2, Scud Race) */
   { "InputGearShift1", "JOY1_BUTTON5" },
   { "InputGearShift2", "JOY1_BUTTON6" },
   { "InputGearShift3", "JOY1_BUTTON7" },
   { "InputGearShift4", "JOY1_BUTTON8" },
   { "InputGearShiftN", "NONE" },

   /* VR4 view change buttons (Daytona 2, Le Mans 24, Scud Race) */
   { "InputVR1", "JOY1_BUTTON1" },
   { "InputVR2", "JOY1_BUTTON2" },
   { "InputVR3", "JOY1_BUTTON3" },
   { "InputVR4", "JOY1_BUTTON4" },

   /* The second wheel (OutRunners, Stadium Cross, F1 Exhaust Note) */
   { "InputSteeringLeft2", "NONE" },
   { "InputSteeringRight2", "NONE" },
   { "InputSteering2", "JOY2_XAXIS" },
   { "InputAccelerator2", "JOY2_RZAXIS_POS" },  /* R2 */
   { "InputBrake2", "JOY2_ZAXIS_POS" },  /* L2 */
   { "InputGearShiftUp2", "JOY2_BUTTON6" },  /* R */
   { "InputGearShiftDown2", "JOY2_BUTTON5" },  /* L */
   { "InputSecondVR1", "JOY2_BUTTON25" },  /* D-Pad Up */
   { "InputSecondVR2", "JOY2_BUTTON26" },  /* D-Pad Down */
   { "InputSecondVR3", "JOY2_BUTTON27" },  /* D-Pad Left */

   /* Single view change button (Dirt Devils, ECA, Harley-Davidson, Sega Rally 2) */
   { "InputViewChange", "JOY1_BUTTON1" },

   /* Handbrake (Sega Rally 2) */
   { "InputHandBrake", "JOY1_BUTTON2" },

   /* Harley-Davidson controls */
   { "InputRearBrake", "JOY1_BUTTON2" },
   { "InputMusicSelect", "JOY1_BUTTON3" },

   /* Virtual On macros */
   { "InputTwinJoyTurnLeft", "JOY1_RXAXIS_NEG" },
   { "InputTwinJoyTurnRight", "JOY1_RXAXIS_POS" },
   { "InputTwinJoyForward", "KEY_UP,JOY1_YAXIS_NEG" },
   { "InputTwinJoyReverse", "KEY_DOWN,JOY1_YAXIS_POS" },
   { "InputTwinJoyStrafeLeft", "KEY_LEFT,JOY1_XAXIS_NEG" },
   { "InputTwinJoyStrafeRight", "KEY_RIGHT,JOY1_XAXIS_POS" },
   { "InputTwinJoyJump", "JOY1_BUTTON1" },
   { "InputTwinJoyCrouch", "JOY1_BUTTON2" },

   /* Virtual On individual joystick mapping */
   { "InputTwinJoyLeft1", "NONE" },
   { "InputTwinJoyLeft2", "NONE" },
   { "InputTwinJoyRight1", "NONE" },
   { "InputTwinJoyRight2", "NONE" },
   { "InputTwinJoyUp1", "NONE" },
   { "InputTwinJoyUp2", "NONE" },
   { "InputTwinJoyDown1", "NONE" },
   { "InputTwinJoyDown2", "NONE" },

   /* Virtual On buttons */
   { "InputTwinJoyShot1", "JOY1_BUTTON5" },
   { "InputTwinJoyShot2", "JOY1_BUTTON6" },
   { "InputTwinJoyTurbo1", "JOY1_BUTTON7" },
   { "InputTwinJoyTurbo2", "JOY1_BUTTON8" },

   /* Analog joystick (Star Wars Trilogy) */
   { "InputAnalogJoyLeft", "KEY_LEFT" },
   { "InputAnalogJoyRight", "KEY_RIGHT" },
   { "InputAnalogJoyUp", "KEY_UP" },
   { "InputAnalogJoyDown", "KEY_DOWN" },
   { "InputAnalogJoyX", "MOUSE7_XAXIS" },
   { "InputAnalogJoyY", "MOUSE7_YAXIS" },
   { "InputAnalogJoyTrigger", "MOUSE7_LEFT_BUTTON" },
   { "InputAnalogJoyEvent", "MOUSE7_RIGHT_BUTTON" },
   { "InputAnalogJoyTrigger2", "MOUSE7_BUTTON4" },
   { "InputAnalogJoyEvent2", "MOUSE7_BUTTON5" },

   /* Throttle and view buttons (Star Wars Arcade, Wing War) */
   { "InputThrottle", "JOY1_RZAXIS_POS" },  /* R2 */
   { "InputThrottleUp", "KEY_X,JOY1_RYAXIS_NEG" },  /* the right stick */
   { "InputThrottleDown", "KEY_Z,JOY1_RYAXIS_POS" },
   { "InputFlightView1", "KEY_Q,JOY1_BUTTON25" },  /* D-Pad Up */
   { "InputFlightView2", "KEY_W,JOY1_BUTTON26" },  /* D-Pad Down */
   { "InputFlightView3", "KEY_E,JOY1_BUTTON27" },  /* D-Pad Left */
   { "InputFlightView4", "KEY_R,JOY1_BUTTON28" },  /* D-Pad Right */

   /* The gunner's joystick (Star Wars Arcade) */
   { "InputAnalogJoy2Left", "NONE" },
   { "InputAnalogJoy2Right", "NONE" },
   { "InputAnalogJoy2Up", "NONE" },
   { "InputAnalogJoy2Down", "NONE" },
   { "InputAnalogJoy2X", "JOY2_XAXIS" },
   { "InputAnalogJoy2Y", "JOY2_YAXIS" },
   { "InputAnalogJoy2Trigger", "JOY2_BUTTON1" },
   { "InputAnalogJoy2Trigger2", "JOY2_BUTTON2" },
   { "InputThrottleUp2", "JOY2_RYAXIS_NEG" },  /* Air Rescue */
   { "InputThrottleDown2", "JOY2_RYAXIS_POS" },

   /* Light guns (Lost World) */
   { "InputGunLeft", "KEY_LEFT" },
   { "InputGunRight", "KEY_RIGHT" },
   { "InputGunUp", "KEY_UP" },
   { "InputGunDown", "KEY_DOWN" },
   { "InputGunX", "MOUSE_XAXIS,JOY1_XAXIS" },
   { "InputGunY", "MOUSE_YAXIS,JOY1_YAXIS" },
   { "InputTrigger", "JOY1_BUTTON1,MOUSE_LEFT_BUTTON" },
   { "InputOffscreen", "JOY1_BUTTON2,MOUSE_RIGHT_BUTTON" },
   { "InputAutoTrigger", "0" },
   { "InputGunPedal", "KEY_X,JOY1_BUTTON2,JOY1_RZAXIS_POS,MOUSE_RIGHT_BUTTON" },  /* Time Crisis */
   { "InputGunLeft2", "NONE" },
   { "InputGunRight2", "NONE" },
   { "InputGunUp2", "NONE" },
   { "InputGunDown2", "NONE" },
   { "InputGunX2", "JOY2_XAXIS" },
   { "InputGunY2", "JOY2_YAXIS" },
   { "InputTrigger2", "JOY2_BUTTON1" },
   { "InputOffscreen2", "JOY2_BUTTON2" },
   { "InputAutoTrigger2", "0" },

   /* Analog guns (Ocean Hunter, LA Machineguns) */
   { "InputAnalogGunLeft", "KEY_LEFT" },
   { "InputAnalogGunRight", "KEY_RIGHT" },
   { "InputAnalogGunUp", "KEY_UP" },
   { "InputAnalogGunDown", "KEY_DOWN" },
   { "InputAnalogGunX", "MOUSE5_XAXIS" },
   { "InputAnalogGunY", "MOUSE5_YAXIS" },
   { "InputAnalogTriggerLeft", "MOUSE5_LEFT_BUTTON" },
   { "InputAnalogTriggerRight", "MOUSE5_RIGHT_BUTTON" },
   { "InputAnalogGunLeft2", "NONE" },
   { "InputAnalogGunRight2", "NONE" },
   { "InputAnalogGunUp2", "NONE" },
   { "InputAnalogGunDown2", "NONE" },
   { "InputAnalogGunX2", "MOUSE6_XAXIS" },
   { "InputAnalogGunY2", "MOUSE6_YAXIS" },
   { "InputAnalogTriggerLeft2", "MOUSE6_LEFT_BUTTON" },
   { "InputAnalogTriggerRight2", "MOUSE6_RIGHT_BUTTON" },

   /* Ski Champ controls */
   { "InputSkiLeft", "KEY_LEFT" },
   { "InputSkiRight", "KEY_RIGHT" },
   { "InputSkiUp", "KEY_UP" },
   { "InputSkiDown", "KEY_DOWN" },
   { "InputSkiX", "JOY1_XAXIS" },
   { "InputSkiY", "JOY1_YAXIS" },
   { "InputSkiPollLeft", "JOY1_BUTTON1" },
   { "InputSkiPollRight", "JOY1_BUTTON2" },
   { "InputSkiSelect1", "JOY1_BUTTON3" },
   { "InputSkiSelect2", "JOY1_BUTTON4" },
   { "InputSkiSelect3", "JOY1_BUTTON5" },

   /* Magical Truck Adventure controls */
   { "InputMagicalLeverUp1", "KEY_UP" },
   { "InputMagicalLeverDown1", "KEY_DOWN" },
   { "InputMagicalLeverUp2", "NONE" },
   { "InputMagicalLeverDown2", "NONE" },
   { "InputMagicalLever1", "JOY1_YAXIS" },
   { "InputMagicalLever2", "JOY2_YAXIS" },
   { "InputMagicalPedal1", "JOY1_BUTTON1" },
   { "InputMagicalPedal2", "JOY2_BUTTON1" },

   /* Sega Bass Fishing / Get Bass controls */
   { "InputFishingRodLeft", "KEY_LEFT" },
   { "InputFishingRodRight", "KEY_RIGHT" },
   { "InputFishingRodUp", "KEY_UP" },
   { "InputFishingRodDown", "KEY_DOWN" },
   { "InputFishingStickLeft", "NONE" },
   { "InputFishingStickRight", "NONE" },
   { "InputFishingStickUp", "NONE" },
   { "InputFishingStickDown", "NONE" },
   { "InputFishingRodX", "JOY1_XAXIS" },
   { "InputFishingRodY", "JOY1_YAXIS" },
   { "InputFishingStickX", "JOY1_RXAXIS" },
   { "InputFishingStickY", "JOY1_RYAXIS" },
   { "InputFishingReel", "JOY1_ZAXIS_POS" },
   { "InputFishingCast", "JOY1_BUTTON1" },
   { "InputFishingSelect", "JOY1_BUTTON2" },
   { "InputFishingTension", "JOY1_ZAXIS_NEG" },
   { NULL, NULL }
};

/*
 * MOUSE5 and MOUSE6 are the gun cursors of the players and MOUSE7 the yoke of
 * Star Wars Trilogy, which the input devices make from the sources the Gun Input
 * Mode and Star Wars Trilogy Input Mode options select. An older Supermodel.ini
 * maps mouse and stick themselves, and of those the mouse, hardly ever exactly in
 * the centre, would always win.
 */
static const config_default_t pointer_layout[] = {
   { "InputAnalogGunX", "MOUSE5_XAXIS" },
   { "InputAnalogGunY", "MOUSE5_YAXIS" },
   { "InputAnalogTriggerLeft", "MOUSE5_LEFT_BUTTON" },
   { "InputAnalogTriggerRight", "MOUSE5_RIGHT_BUTTON" },
   { "InputAnalogGunX2", "MOUSE6_XAXIS" },
   { "InputAnalogGunY2", "MOUSE6_YAXIS" },
   { "InputAnalogTriggerLeft2", "MOUSE6_LEFT_BUTTON" },
   { "InputAnalogTriggerRight2", "MOUSE6_RIGHT_BUTTON" },

   /* The digital half inputs stay on the keyboard: mapped to the stick's
    * threshold switches (JOY1_BUTTON11-14), they override the axis with a
    * full deflection beyond a quarter of the stick's travel and bypass the
    * yoke's cabinet orientation. */
   { "InputAnalogJoyUp", "KEY_UP" },
   { "InputAnalogJoyDown", "KEY_DOWN" },
   { "InputAnalogJoyLeft", "KEY_LEFT" },
   { "InputAnalogJoyRight", "KEY_RIGHT" },
   { "InputAnalogJoyX", "MOUSE7_XAXIS" },
   { "InputAnalogJoyY", "MOUSE7_YAXIS" },
   { "InputAnalogJoyTrigger", "MOUSE7_LEFT_BUTTON" },
   { "InputAnalogJoyEvent", "MOUSE7_RIGHT_BUTTON" },
   { "InputAnalogJoyTrigger2", "MOUSE7_BUTTON4" },
   { "InputAnalogJoyEvent2", "MOUSE7_BUTTON5" },
   { NULL, NULL }
};

/* A light gun's Start and Select, or the mouse's X1 and X2, are Start and Coin */
static const config_default_t gun_buttons[] = {
   { "InputStart1", "KEY_1,JOY1_BUTTON9,MOUSE5_BUTTON4" },
   { "InputCoin1", "KEY_3,JOY1_BUTTON10,MOUSE5_BUTTON5" },
   { "InputStart2", "KEY_2,JOY2_BUTTON9,MOUSE6_BUTTON4" },
   { "InputCoin2", "KEY_4,JOY2_BUTTON10,MOUSE6_BUTTON5" },
   { NULL, NULL }
};

/*
 * The yoke's second Trigger/Event pair comes from a second mouse or light gun, so
 * the first mouse's X1/X2 buttons and the first light gun's Start/Select are free
 */
static const config_default_t yoke_buttons[] = {
   { "InputStart1", "KEY_1,JOY1_BUTTON9,MOUSE1_BUTTON4,MOUSE3_BUTTON4" },
   { "InputCoin1", "KEY_3,JOY1_BUTTON10,MOUSE1_BUTTON5,MOUSE3_BUTTON5" },
   { NULL, NULL }
};

/* One player has both sticks */
static const config_default_t two_sticks_layout[] = {
   { "InputAnalogJoy2X", "JOY1_RXAXIS" },
   { "InputAnalogJoy2Y", "JOY1_RYAXIS" },
   { NULL, NULL }
};

static const config_default_t service_layout[] = {
   /* L3 with R3 = Test, R3 = Service (or L/R with the shoulder option); the
    * second pair is L2/R2 on that option and player 2's L3/R3. */
   { "InputTestA", "KEY_6,JOY1_BUTTON21" },
   { "InputServiceA", "KEY_5,JOY1_BUTTON22" },
   { "InputTestB", "KEY_8,JOY1_BUTTON23,JOY2_BUTTON21" },
   { "InputServiceB", "KEY_7,JOY1_BUTTON24,JOY2_BUTTON22" },
   { NULL, NULL }
};

/* The views are on the D-Pad alone (JOY1_BUTTON25-28 = up/down/left/right) */
static const config_default_t vr4_layout[] = {
   { "InputVR1", "JOY1_BUTTON25" },  /* Red: D-Pad Up */
   { "InputVR2", "JOY1_BUTTON26" },  /* Blue: D-Pad Down */
   { "InputVR3", "JOY1_BUTTON27" },  /* Yellow: D-Pad Left */
   { "InputVR4", "JOY1_BUTTON28" },  /* Green: D-Pad Right */
   { NULL, NULL }
};

static const config_default_t harley_layout[] = {
   { "InputRearBrake", "JOY1_BUTTON1" },  /* B */
   { "InputMusicSelect", "JOY1_BUTTON2" },  /* A */
   { NULL, NULL }
};

/* Virtual On 2: each analog stick is one cabinet stick */
static const config_default_t twin_joysticks_layout[] = {
   { "InputTwinJoyTurnLeft", "NONE" },
   { "InputTwinJoyTurnRight", "NONE" },
   { "InputTwinJoyForward", "KEY_UP" },
   { "InputTwinJoyReverse", "KEY_DOWN" },
   { "InputTwinJoyStrafeLeft", "KEY_LEFT" },
   { "InputTwinJoyStrafeRight", "KEY_RIGHT" },
   { "InputTwinJoyJump", "NONE" },
   { "InputTwinJoyCrouch", "NONE" },
   { "InputTwinJoyLeft1", "JOY1_XAXIS_NEG" },
   { "InputTwinJoyRight1", "JOY1_XAXIS_POS" },
   { "InputTwinJoyUp1", "JOY1_YAXIS_NEG" },
   { "InputTwinJoyDown1", "JOY1_YAXIS_POS" },
   { "InputTwinJoyLeft2", "JOY1_RXAXIS_NEG" },
   { "InputTwinJoyRight2", "JOY1_RXAXIS_POS" },
   { "InputTwinJoyUp2", "JOY1_RYAXIS_NEG" },
   { "InputTwinJoyDown2", "JOY1_RYAXIS_POS" },
   { "InputTwinJoyShot1", "JOY1_BUTTON7" },  /* L2 */
   { "InputTwinJoyShot2", "JOY1_BUTTON8" },  /* R2 */
   { "InputTwinJoyTurbo1", "JOY1_BUTTON5" },  /* L */
   { "InputTwinJoyTurbo2", "JOY1_BUTTON6" },  /* R */
   { NULL, NULL }
};

/* Reel on R2, line tension on L2, cast on B or Start */
static const config_default_t fishing_layout[] = {
   { "InputFishingReel", "JOY1_RZAXIS_POS" },
   { "InputFishingTension", "JOY1_ZAXIS_POS" },
   { "InputFishingCast", "JOY1_BUTTON1,JOY1_BUTTON9" },
   { "InputFishingSelect", "JOY1_BUTTON2" },
   { NULL, NULL }
};

/*
 * Poles on L/R, the three selections on Y, B/Start and A. The generic Start 1
 * shares its bit with Select 3, so it is unbound and Start only is the centre one.
 */
static const config_default_t ski_layout[] = {
   { "InputSkiPollLeft", "JOY1_BUTTON5" },
   { "InputSkiPollRight", "JOY1_BUTTON6" },
   { "InputSkiSelect1", "JOY1_BUTTON3" },
   { "InputSkiSelect2", "JOY1_BUTTON1,JOY1_BUTTON9" },
   { "InputSkiSelect3", "JOY1_BUTTON2" },
   { "InputStart1", "NONE" },
   { NULL, NULL }
};

/*
 * Pedals on the triggers, L/R shift. The pedals have no D-Pad: a digital source
 * takes some frames to go back to nothing and overrides the trigger until then.
 */
static const config_default_t driving_layout[] = {
   { "InputAccelerator", "KEY_UP,JOY1_RZAXIS_POS" },  /* R2 */
   { "InputBrake", "KEY_DOWN,JOY1_ZAXIS_POS" },  /* L2 */
   { "InputGearShiftUp", "JOY1_BUTTON6" },  /* R */
   { "InputGearShiftDown", "JOY1_BUTTON5" },  /* L */

   /* Direct gears are bound only by the gate layout below. Keyboard keys
    * (KEY_*) can be added in Supermodel.ini. */
   { "InputGearShift1", "NONE" },
   { "InputGearShift2", "NONE" },
   { "InputGearShift3", "NONE" },
   { "InputGearShift4", "NONE" },
   { NULL, NULL }
};

static const config_default_t driving_layout_sequential[] = {
   /* Right stick also acts as a sequential lever. */
   { "InputGearShiftUp", "JOY1_BUTTON6,JOY1_RYAXIS_NEG" },
   { "InputGearShiftDown", "JOY1_BUTTON5,JOY1_RYAXIS_POS" },
   { NULL, NULL }
};

static const config_default_t driving_layout_gate[] = {
   /* Right stick = 4-gear gate */
   { "InputGearShift1", "JOY1_RYAXIS_NEG" },  /* stick up */
   { "InputGearShift2", "JOY1_RYAXIS_POS" },  /* stick down */
   { "InputGearShift3", "JOY1_RXAXIS_NEG" },  /* stick left */
   { "InputGearShift4", "JOY1_RXAXIS_POS" },  /* stick right */
   { NULL, NULL }
};

static const config_default_t driving_layout_h_gate[] = {
   /* Right stick diagonals = H-pattern, which the input devices decode */
   { "InputGearShift1", "JOY1_BUTTON17" },  /* up-left */
   { "InputGearShift2", "JOY1_BUTTON18" },  /* down-left */
   { "InputGearShift3", "JOY1_BUTTON19" },  /* up-right */
   { "InputGearShift4", "JOY1_BUTTON20" },  /* down-right */
   { NULL, NULL }
};

void config_set_defaults(config_t *config)
{
   config_set_table(config, defaults);
}

void config_apply_driving_layout(config_t *config)
{
   config_set_table(config, driving_layout);
   switch (g_options.driving_layout)
   {
      case DRIVING_LAYOUT_SEQUENTIAL:
         config_set_table(config, driving_layout_sequential);
         break;
      case DRIVING_LAYOUT_GATE:
         config_set_table(config, driving_layout_gate);
         break;
      case DRIVING_LAYOUT_H_GATE:
         config_set_table(config, driving_layout_h_gate);
         break;
      default:
         break;
   }
}

void config_apply_layouts(config_t *config, uint32_t inputs)
{
   config_apply_driving_layout(config);

   config_set_table(config, service_layout);
   if (inputs & GAME_INPUT_VR4)
      config_set_table(config, vr4_layout);
   if (inputs & GAME_INPUT_VIEWCHANGE)
      config_set(config, "InputViewChange", "JOY1_BUTTON25");   /* D-Pad Up */
   if (inputs & GAME_INPUT_SHIFT4)
      config_set(config, "InputGearShiftN", "JOY1_BUTTON3");    /* Y */
   if (inputs & GAME_INPUT_HANDBRAKE)
      config_set(config, "InputHandBrake", "JOY1_BUTTON1");     /* B */
   if (inputs & GAME_INPUT_HARLEY)
      config_set_table(config, harley_layout);
   if (inputs & GAME_INPUT_TWIN_JOYSTICKS)
      config_set_table(config, twin_joysticks_layout);
   if (inputs & GAME_INPUT_FISHING)
      config_set_table(config, fishing_layout);
   if (inputs & GAME_INPUT_SKI)
      config_set_table(config, ski_layout);
   if (inputs & GAME_INPUT_TWO_STICKS)
      config_set_table(config, two_sticks_layout);

   config_set_table(config, pointer_layout);
   if (inputs & (GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2))
      config_set_table(config, gun_buttons);
   if (inputs & GAME_INPUT_ANALOG_JOYSTICK)
      config_set_table(config, yoke_buttons);
}
