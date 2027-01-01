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
 * libretroInput.c
 *
 * The joypads, mice and light guns of the frontend, and the cursors made of them.
 */

#include <stdlib.h>
#include <string.h>
#ifndef _MSC_VER
#include <strings.h>
#endif

#include <compat/posix_string.h>

#include "CoreOptionsTypes.h"
#include "libretroInput.h"
#include "libretro_cbs.h"
#include "Model3/DriveBoard/DriveBoard.h"

#define STICK_THRESHOLD    8000     /* where a stick counts as a direction */
#define GEAR_THRESHOLD     16000
#define CURSOR_DEAD_ZONE   6000
#define CURSOR_MAX_SPEED   12

struct key_name
{
   const char *name;
   uint16_t    code;
   uint16_t    code2;
};

/* The names keys have in mappings, after KEY_ */
static const struct key_name keys[] = {
   { "BACKSPACE",      RETROK_BACKSPACE, 0 },
   { "TAB",            RETROK_TAB, 0 },
   { "CLEAR",          RETROK_CLEAR, 0 },
   { "RETURN",         RETROK_RETURN, 0 },
   { "PAUSE",          RETROK_PAUSE, 0 },
   { "ESCAPE",         RETROK_ESCAPE, 0 },
   { "SPACE",          RETROK_SPACE, 0 },
   { "EXCLAIM",        RETROK_EXCLAIM, 0 },
   { "DBLQUOTE",       RETROK_QUOTEDBL, 0 },
   { "HASH",           RETROK_HASH, 0 },
   { "DOLLAR",         RETROK_DOLLAR, 0 },
   { "AMPERSAND",      RETROK_AMPERSAND, 0 },
   { "QUOTE",          RETROK_QUOTE, 0 },
   { "LEFTPAREN",      RETROK_LEFTPAREN, 0 },
   { "RIGHTPAREN",     RETROK_RIGHTPAREN, 0 },
   { "ASTERISK",       RETROK_ASTERISK, 0 },
   { "PLUS",           RETROK_PLUS, 0 },
   { "COMMA",          RETROK_COMMA, 0 },
   { "MINUS",          RETROK_MINUS, 0 },
   { "PERIOD",         RETROK_PERIOD, 0 },
   { "SLASH",          RETROK_SLASH, 0 },
   { "0",              RETROK_0, 0 },
   { "1",              RETROK_1, 0 },
   { "2",              RETROK_2, 0 },
   { "3",              RETROK_3, 0 },
   { "4",              RETROK_4, 0 },
   { "5",              RETROK_5, 0 },
   { "6",              RETROK_6, 0 },
   { "7",              RETROK_7, 0 },
   { "8",              RETROK_8, 0 },
   { "9",              RETROK_9, 0 },
   { "COLON",          RETROK_COLON, 0 },
   { "SEMICOLON",      RETROK_SEMICOLON, 0 },
   { "LESS",           RETROK_LESS, 0 },
   { "EQUALS",         RETROK_EQUALS, 0 },
   { "GREATER",        RETROK_GREATER, 0 },
   { "QUESTION",       RETROK_QUESTION, 0 },
   { "AT",             RETROK_AT, 0 },
   { "LEFTBRACKET",    RETROK_LEFTBRACKET, 0 },
   { "BACKSLASH",      RETROK_BACKSLASH, 0 },
   { "RIGHTBRACKET",   RETROK_RIGHTBRACKET, 0 },
   { "CARET",          RETROK_CARET, 0 },
   { "UNDERSCORE",     RETROK_UNDERSCORE, 0 },
   { "BACKQUOTE",      RETROK_BACKQUOTE, 0 },
   { "A",              RETROK_a, 0 },
   { "B",              RETROK_b, 0 },
   { "C",              RETROK_c, 0 },
   { "D",              RETROK_d, 0 },
   { "E",              RETROK_e, 0 },
   { "F",              RETROK_f, 0 },
   { "G",              RETROK_g, 0 },
   { "H",              RETROK_h, 0 },
   { "I",              RETROK_i, 0 },
   { "J",              RETROK_j, 0 },
   { "K",              RETROK_k, 0 },
   { "L",              RETROK_l, 0 },
   { "M",              RETROK_m, 0 },
   { "N",              RETROK_n, 0 },
   { "O",              RETROK_o, 0 },
   { "P",              RETROK_p, 0 },
   { "Q",              RETROK_q, 0 },
   { "R",              RETROK_r, 0 },
   { "S",              RETROK_s, 0 },
   { "T",              RETROK_t, 0 },
   { "U",              RETROK_u, 0 },
   { "V",              RETROK_v, 0 },
   { "W",              RETROK_w, 0 },
   { "X",              RETROK_x, 0 },
   { "Y",              RETROK_y, 0 },
   { "Z",              RETROK_z, 0 },
   { "DEL",            RETROK_DELETE, 0 },
   { "KEYPAD0",        RETROK_KP0, 0 },
   { "KEYPAD1",        RETROK_KP1, 0 },
   { "KEYPAD2",        RETROK_KP2, 0 },
   { "KEYPAD3",        RETROK_KP3, 0 },
   { "KEYPAD4",        RETROK_KP4, 0 },
   { "KEYPAD5",        RETROK_KP5, 0 },
   { "KEYPAD6",        RETROK_KP6, 0 },
   { "KEYPAD7",        RETROK_KP7, 0 },
   { "KEYPAD8",        RETROK_KP8, 0 },
   { "KEYPAD9",        RETROK_KP9, 0 },
   { "KEYPADPERIOD",   RETROK_KP_PERIOD, 0 },
   { "KEYPADDIVIDE",   RETROK_KP_DIVIDE, 0 },
   { "KEYPADMULTIPLY", RETROK_KP_MULTIPLY, 0 },
   { "KEYPADMINUS",    RETROK_KP_MINUS, 0 },
   { "KEYPADPLUS",     RETROK_KP_PLUS, 0 },
   { "KEYPADENTER",    RETROK_KP_ENTER, 0 },
   { "KEYPADEQUALS",   RETROK_KP_EQUALS, 0 },
   { "UP",             RETROK_UP, 0 },
   { "DOWN",           RETROK_DOWN, 0 },
   { "RIGHT",          RETROK_RIGHT, 0 },
   { "LEFT",           RETROK_LEFT, 0 },
   { "INSERT",         RETROK_INSERT, 0 },
   { "HOME",           RETROK_HOME, 0 },
   { "END",            RETROK_END, 0 },
   { "PGUP",           RETROK_PAGEUP, 0 },
   { "PGDN",           RETROK_PAGEDOWN, 0 },
   { "F1",             RETROK_F1, 0 },
   { "F2",             RETROK_F2, 0 },
   { "F3",             RETROK_F3, 0 },
   { "F4",             RETROK_F4, 0 },
   { "F5",             RETROK_F5, 0 },
   { "F6",             RETROK_F6, 0 },
   { "F7",             RETROK_F7, 0 },
   { "F8",             RETROK_F8, 0 },
   { "F9",             RETROK_F9, 0 },
   { "F10",            RETROK_F10, 0 },
   { "F11",            RETROK_F11, 0 },
   { "F12",            RETROK_F12, 0 },
   { "F13",            RETROK_F13, 0 },
   { "F14",            RETROK_F14, 0 },
   { "F15",            RETROK_F15, 0 },
   { "NUMLOCK",        RETROK_NUMLOCK, 0 },
   { "CAPSLOCK",       RETROK_CAPSLOCK, 0 },
   { "SCROLLLOCK",     RETROK_SCROLLOCK, 0 },
   { "RIGHTSHIFT",     RETROK_RSHIFT, 0 },
   { "LEFTSHIFT",      RETROK_LSHIFT, 0 },
   { "RIGHTCTRL",      RETROK_RCTRL, 0 },
   { "LEFTCTRL",       RETROK_LCTRL, 0 },
   { "RIGHTALT",       RETROK_RALT, 0 },
   { "LEFTALT",        RETROK_LALT, 0 },
   { "RIGHTMETA",      RETROK_RMETA, 0 },
   { "LEFTMETA",       RETROK_LMETA, 0 },
   { "RIGHTWINDOWS",   RETROK_RSUPER, 0 },
   { "LEFTWINDOWS",    RETROK_LSUPER, 0 },
   { "ALTGR",          RETROK_MODE, 0 },
   { "COMPOSE",        RETROK_COMPOSE, 0 },
   { "HELP",           RETROK_HELP, 0 },
   { "PRINT",          RETROK_PRINT, 0 },
   { "SYSREQ",         RETROK_SYSREQ, 0 },
   { "BREAK",          RETROK_BREAK, 0 },
   { "MENU",           RETROK_MENU, 0 },
   { "POWER",          RETROK_POWER, 0 },
   { "SHIFT",          RETROK_LSHIFT, RETROK_RSHIFT },
   { "CTRL",           RETROK_LCTRL, RETROK_RCTRL },
   { "ALT",            RETROK_LALT, RETROK_RALT },
   { "EURO",           0, 0 },
   { "UNDO",           0, 0 }
};

static int clamp(int value, int min, int max)
{
   return value < min ? min : value > max ? max : value;
}

/******************************************************************************
 Keyboard
******************************************************************************/

bool input_devices_find_key(const char *name, uint16_t codes[2])
{
   size_t i;
   for (i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
   {
      if (!strcasecmp(name, keys[i].name))
      {
         codes[0] = keys[i].code;
         codes[1] = keys[i].code2;
         return true;
      }
   }
   return false;
}

bool input_devices_key(const uint16_t codes[2])
{
   return (codes[0] && input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, codes[0]))
       || (codes[1] && input_state_cb(0, RETRO_DEVICE_KEYBOARD, 0, codes[1]));
}

/******************************************************************************
 Mice and Light Guns
******************************************************************************/

/* A port whose device is None has nothing */
static int16_t read_device(unsigned port, unsigned device, unsigned index, unsigned id)
{
   return g_joypad_enabled[port] ? input_state_cb(port, device, index, id) : 0;
}

#define READ_MOUSE(port, id)    read_device(port, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_##id)
#define READ_LIGHTGUN(port, id) read_device(port, RETRO_DEVICE_LIGHTGUN, 0, RETRO_DEVICE_ID_LIGHTGUN_##id)

static void read_mouse(input_devices_t *d, unsigned port)
{
   const unsigned mouse = INPUT_PORT_MOUSE + port;
   uint8_t *buttons     = d->mouse_buttons[mouse];
   int16_t *axes        = d->mouse_axes[mouse];

   d->mouse_dx[port] = READ_MOUSE(port, X);
   d->mouse_dy[port] = READ_MOUSE(port, Y);
   d->mouse_x[port]  = clamp(d->mouse_x[port] + d->mouse_dx[port], d->x, d->x + d->width - 1);
   d->mouse_y[port]  = clamp(d->mouse_y[port] + d->mouse_dy[port], d->y, d->y + d->height - 1);
   axes[INPUT_AXIS_X] = (int16_t)d->mouse_x[port];
   axes[INPUT_AXIS_Y] = (int16_t)d->mouse_y[port];

   d->mouse_wheel[mouse] = 0;
   if (READ_MOUSE(port, WHEELUP))
      d->mouse_wheel[mouse] = 1;
   else if (READ_MOUSE(port, WHEELDOWN))
      d->mouse_wheel[mouse] = -1;
   axes[INPUT_AXIS_Z] = (int16_t)(axes[INPUT_AXIS_Z] + 5 * d->mouse_wheel[mouse]);

   buttons[0] = READ_MOUSE(port, LEFT) != 0;
   buttons[1] = READ_MOUSE(port, MIDDLE) != 0;
   buttons[2] = READ_MOUSE(port, RIGHT) != 0;
   buttons[3] = READ_MOUSE(port, BUTTON_4) != 0;
   buttons[4] = READ_MOUSE(port, BUTTON_5) != 0;
}

/* Where an axis from -32768 to 32767 is on so many pixels */
static float scale_axis(int16_t axis, int extent)
{
   return ((float)axis + 32768.0f) / 65535.0f * (float)(extent - 1);
}

static void read_lightgun(input_devices_t *d, unsigned port)
{
   const unsigned mouse  = INPUT_PORT_LIGHTGUN + port;
   uint8_t *buttons      = d->mouse_buttons[mouse];
   const int16_t x       = READ_LIGHTGUN(port, SCREEN_X);
   const int16_t y       = READ_LIGHTGUN(port, SCREEN_Y);
   const bool offscreen  = READ_LIGHTGUN(port, IS_OFFSCREEN) != 0;
   const bool reload     = READ_LIGHTGUN(port, RELOAD) != 0;
   const bool aux_a      = READ_LIGHTGUN(port, AUX_A) != 0;

   d->lightgun_valid[port]     = !offscreen && x != -0x8000 && y != -0x8000;
   d->lightgun_moved[port]     = d->lightgun_valid[port] && (!d->lightgun_known
         || x != d->lightgun_x[port] || y != d->lightgun_y[port]);
   d->lightgun_x[port]         = x;
   d->lightgun_y[port]         = y;
   d->lightgun_offscreen[port] = offscreen;
   d->lightgun_trigger[port]   = READ_LIGHTGUN(port, TRIGGER) != 0;
   d->lightgun_reload[port]    = reload;
   d->lightgun_aux_a[port]     = aux_a;

   d->mouse_axes[mouse][INPUT_AXIS_X] = (int16_t)(d->x + (int)scale_axis(x, d->width));
   d->mouse_axes[mouse][INPUT_AXIS_Y] = (int16_t)(d->y + (int)scale_axis(y, d->height));

   buttons[0] = d->lightgun_trigger[port];
   /*
    * Ocean Hunter has a second trigger. AUX_A is the natural one; Reload is too,
    * as RetroArch has it on the second mouse button, but while the gun points off
    * the screen it is a real reload and must not fire the second weapon.
    */
   buttons[2] = d->gun_reloads_offscreen ? reload : aux_a || (reload && !offscreen);
   buttons[3] = READ_LIGHTGUN(port, START) != 0;
   buttons[4] = READ_LIGHTGUN(port, SELECT) != 0;
}

/*
 * Many frontend drivers have one pointer and report it on every port. Player 2
 * would then mirror player 1's aim and shots, so port 2's mouse and light gun do
 * not count until they have reported something port 1's did not.
 */
static void find_second_pointers(input_devices_t *d)
{
   const uint8_t *mouse1 = d->mouse_buttons[INPUT_PORT_MOUSE];
   const uint8_t *mouse2 = d->mouse_buttons[INPUT_PORT_MOUSE + 1];

   if (     (     (d->mouse_dx[1] || d->mouse_dy[1])
               && (d->mouse_dx[1] != d->mouse_dx[0] || d->mouse_dy[1] != d->mouse_dy[0]))
         || (mouse2[0] && !mouse1[0]) || (mouse2[2] && !mouse1[2]))
      d->port2_mouse = true;
   if (     (     d->lightgun_valid[1]
               && (d->lightgun_x[1] != d->lightgun_x[0] || d->lightgun_y[1] != d->lightgun_y[0]))
         || (d->lightgun_trigger[1] && !d->lightgun_trigger[0]))
      d->port2_lightgun = true;
}

/******************************************************************************
 Joypads
******************************************************************************/

static unsigned read_joypad_buttons(const input_devices_t *d, unsigned port)
{
   unsigned buttons = 0;
   unsigned id;
   if (d->joypad_mask)
      return (uint16_t)read_device(port, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_MASK);
   for (id = RETRO_DEVICE_ID_JOYPAD_B; id <= RETRO_DEVICE_ID_JOYPAD_R3; id++)
      if (read_device(port, RETRO_DEVICE_JOYPAD, 0, id))
         buttons |= 1u << id;
   return buttons;
}

static void read_joypad(input_devices_t *d, unsigned port)
{
   static const uint8_t ids[10] = {
      RETRO_DEVICE_ID_JOYPAD_B, RETRO_DEVICE_ID_JOYPAD_A,
      RETRO_DEVICE_ID_JOYPAD_Y, RETRO_DEVICE_ID_JOYPAD_X,
      RETRO_DEVICE_ID_JOYPAD_L, RETRO_DEVICE_ID_JOYPAD_R,
      RETRO_DEVICE_ID_JOYPAD_L2, RETRO_DEVICE_ID_JOYPAD_R2,
      RETRO_DEVICE_ID_JOYPAD_START, RETRO_DEVICE_ID_JOYPAD_SELECT
   };
   const unsigned pressed = read_joypad_buttons(d, port);
   int16_t *axes          = d->joy_axes[port];
   uint8_t *buttons       = d->joy_buttons[port];
   uint8_t *stick         = buttons + INPUT_JOY_BUTTON_STICK;
   uint8_t *dpad          = buttons + INPUT_JOY_BUTTON_DPAD;
   uint8_t *service       = buttons + INPUT_JOY_BUTTON_SERVICE;
   unsigned i;

#define PRESSED(id) ((pressed >> RETRO_DEVICE_ID_JOYPAD_##id) & 1)
   axes[INPUT_AXIS_X]  = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
   axes[INPUT_AXIS_Y]  = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
   axes[INPUT_AXIS_RX] = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
   axes[INPUT_AXIS_RY] = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
   axes[INPUT_AXIS_Z]  = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_L2);
   axes[INPUT_AXIS_RZ] = read_device(port, RETRO_DEVICE_ANALOG,
         RETRO_DEVICE_INDEX_ANALOG_BUTTON, RETRO_DEVICE_ID_JOYPAD_R2);

   /* Touch overlays and some pads have L2 and R2 as buttons only: the whole way */
   if (!axes[INPUT_AXIS_Z] && PRESSED(L2))
      axes[INPUT_AXIS_Z] = 0x7FFF;
   if (!axes[INPUT_AXIS_RZ] && PRESSED(R2))
      axes[INPUT_AXIS_RZ] = 0x7FFF;

   for (i = 0; i < 10; i++)
      buttons[i] = (pressed >> ids[i]) & 1;
   dpad[0]  = PRESSED(UP);
   dpad[1]  = PRESSED(DOWN);
   dpad[2]  = PRESSED(LEFT);
   dpad[3]  = PRESSED(RIGHT);
   stick[0] = dpad[0] || axes[INPUT_AXIS_Y] < -STICK_THRESHOLD;
   stick[1] = dpad[1] || axes[INPUT_AXIS_Y] > STICK_THRESHOLD;
   stick[2] = dpad[2] || axes[INPUT_AXIS_X] < -STICK_THRESHOLD;
   stick[3] = dpad[3] || axes[INPUT_AXIS_X] > STICK_THRESHOLD;

   /* The shoulders of the other players are always controls of the game. A stick is easily pressed by
    * accident, and Test ends the game: it is R3 while L3 is held. Which of the two it is
    * stays until R3 is let go. */
   if (d->service_on_sticks || port)
   {
      if (!PRESSED(R3))
         service[0] = service[1] = 0;
      else if (!service[0] && !service[1])
         service[PRESSED(L3) ? 0 : 1] = 1;
      service[2] = 0;
      service[3] = 0;
   }
   else
   {
      service[0] = PRESSED(L);
      service[1] = PRESSED(R);
      service[2] = PRESSED(L2);
      service[3] = PRESSED(R2);
   }
#undef PRESSED
}

/*
 * The H-pattern layout: the diagonals of the right stick are the gears as on a
 * real lever, 1 up left, 2 down left, 3 up right and 4 down right. A diagonal
 * needs both axes past about half of their way. The gear stays when it is let go.
 */
static void read_gears(input_devices_t *d)
{
   uint8_t *gears = d->joy_buttons[0] + INPUT_JOY_BUTTON_GEAR;
   const int x    = d->joy_axes[0][INPUT_AXIS_RX];
   const int y    = d->joy_axes[0][INPUT_AXIS_RY];

   memset(gears, 0, 4);
   if (     g_options.driving_layout == DRIVING_LAYOUT_H_GATE
         && abs(x) > GEAR_THRESHOLD && abs(y) > GEAR_THRESHOLD)
      gears[(x > 0 ? 2 : 0) + (y > 0 ? 1 : 0)] = 1;
}

/******************************************************************************
 Cursors
******************************************************************************/

/* How many pixels a stick moves a cursor */
static int stick_speed(int axis)
{
   const int magnitude = abs(axis);
   int speed;
   if (magnitude <= CURSOR_DEAD_ZONE)
      return 0;
   speed = 1 + (int)((float)(magnitude - CURSOR_DEAD_ZONE) / (float)(32767 - CURSOR_DEAD_ZONE)
         * (float)(CURSOR_MAX_SPEED - 1) + 0.5f);
   return axis < 0 ? -speed : speed;
}

/* If a cursor is so close to the edge of the screen that a shot there is one off it */
static bool at_edge(int position, int min, int extent)
{
   float normalized;
   if (extent <= 1)
      return false;
   normalized = (float)(position - min) / (float)(extent - 1);
   return normalized <= 0.05f || normalized >= 1.0f - 0.05f;
}

/*
 * The cursor of a player's gun. Of the sources Gun Input Mode has, the last one
 * that moved has it. With a light gun only, the mouse still does while the gun
 * points nowhere.
 */
static void update_gun(input_devices_t *d, unsigned port)
{
   const enum GunInput mode    = g_options.gun_input;
   const bool allow_lightgun   = (!port || d->port2_lightgun)
      && (mode == GUN_INPUT_HYBRID || mode == GUN_INPUT_LIGHTGUN);
   const bool allow_mouse      = (!port || d->port2_mouse) && mode != GUN_INPUT_ANALOG_STICKS;
   const bool allow_stick      = mode == GUN_INPUT_HYBRID || mode == GUN_INPUT_MOUSE_ANALOG
      || mode == GUN_INPUT_ANALOG_STICKS;
   /* L and R double the buttons where they are not Service and Test */
   const bool shoulders_free   = d->service_on_sticks || port == 1;
   const int16_t *lightgun_axes = d->mouse_axes[INPUT_PORT_LIGHTGUN + port];
   const uint8_t *lightgun     = d->mouse_buttons[INPUT_PORT_LIGHTGUN + port];
   const uint8_t *mouse        = d->mouse_buttons[INPUT_PORT_MOUSE + port];
   const uint8_t *joy          = d->joy_buttons[port];
   uint8_t *buttons            = d->mouse_buttons[INPUT_GUN_CURSOR + port];
   int16_t *axes               = d->mouse_axes[INPUT_GUN_CURSOR + port];
   /* A trigger counts as the gun being used also off the screen, where The Lost
    * World reloads. Pointing off it alone does not: some frontends say so of a gun
    * nobody uses. */
   const bool use_lightgun     = allow_lightgun && (mode == GUN_INPUT_LIGHTGUN
         || d->lightgun_moved[port] || d->lightgun_trigger[port]
         || d->lightgun_reload[port] || d->lightgun_aux_a[port]);
   const bool points           = use_lightgun && d->lightgun_valid[port];
   const bool shoots_lightgun  = allow_lightgun && d->lightgun_trigger[port];
   const bool shoots_mouse     = allow_mouse && mouse[0];
   const bool shoots_joy       = allow_stick && (joy[0] || (shoulders_free && joy[5]));

   if (points)
   {
      d->gun_x[port]  = lightgun_axes[INPUT_AXIS_X];
      d->gun_y[port]  = lightgun_axes[INPUT_AXIS_Y];
   }
   else if (allow_mouse && (d->mouse_dx[port] || d->mouse_dy[port]))
   {
      d->gun_x[port] += d->mouse_dx[port];
      d->gun_y[port] += d->mouse_dy[port];
   }
   else if (allow_stick)
   {
      d->gun_x[port] += stick_speed(d->joy_axes[port][INPUT_AXIS_X]);
      d->gun_y[port] += stick_speed(d->joy_axes[port][INPUT_AXIS_Y]);
   }
   d->gun_x[port]     = clamp(d->gun_x[port], d->x, d->x + d->width - 1);
   d->gun_y[port]     = clamp(d->gun_y[port], d->y, d->y + d->height - 1);
   axes[INPUT_AXIS_X] = (int16_t)d->gun_x[port];
   axes[INPUT_AXIS_Y] = (int16_t)d->gun_y[port];

   if (d->gun_reloads_offscreen)
   {
      /*
       * The Lost World reloads with a shot off the screen. A light gun can do that
       * itself; Reload, the right mouse button, A, or L where it is free do it
       * without aiming away, and so does a mouse shot at the edge as an option.
       */
      const bool shot_off = shoots_lightgun && d->lightgun_offscreen[port];
      const bool shot_at_edge = g_options.mouse_edge_offscreen_reload && shoots_mouse && !points
         && (at_edge(d->gun_x[port], d->x, d->width) || at_edge(d->gun_y[port], d->y, d->height));
      const bool shortcut = g_options.offscreen_trigger_reload
         && (  (allow_lightgun && d->lightgun_reload[port])
            || (allow_mouse && mouse[2])
            || (allow_stick && (joy[1] || (shoulders_free && joy[4]))));
      buttons[0] = (shoots_lightgun && !shot_off) || (shoots_mouse && !shot_at_edge) || shoots_joy;
      buttons[2] = shot_off || shortcut || shot_at_edge;
   }
   else
   {
      buttons[0] = shoots_lightgun || shoots_mouse || shoots_joy;
      buttons[2] = (allow_lightgun && lightgun[2]) || (allow_mouse && mouse[2])
         || (allow_stick && joy[1]);
   }
   buttons[3] = (allow_lightgun && lightgun[3]) || (allow_mouse && mouse[3]);
   buttons[4] = (allow_lightgun && lightgun[4]) || (allow_mouse && mouse[4]);
}

/*
 * The yoke of Star Wars Trilogy, one absolute axis out of the sources of its input
 * mode: the position of the stick, with its centre when it is let go, of the light
 * gun, or one the mouse moves. The last one that moved has it, nothing is mixed.
 *
 * The cabinet has Trigger and Event for both hands. The first pair is on port 1;
 * the other is on the mouse or light gun of port 2 if that is one of its own, so
 * that the first one's other buttons are free for Start and Coin.
 */
static void update_yoke(input_devices_t *d)
{
   const enum StarWarsInput mode = g_options.star_wars_input;
   const bool allow_lightgun     = mode == STAR_WARS_INPUT_HYBRID || mode == STAR_WARS_INPUT_LIGHTGUN;
   const bool allow_mouse        = mode != STAR_WARS_INPUT_ANALOG_STICKS;
   const bool allow_stick        = mode == STAR_WARS_INPUT_HYBRID
      || mode == STAR_WARS_INPUT_MOUSE_ANALOG || mode == STAR_WARS_INPUT_ANALOG_STICKS;
   const bool lightgun_valid     = allow_lightgun && d->lightgun_valid[0];
   const bool mouse_moved        = d->mouse_dx[0] || d->mouse_dy[0];
   const bool stick_moved        = abs(d->joy_axes[0][INPUT_AXIS_X]) > CURSOR_DEAD_ZONE
      || abs(d->joy_axes[0][INPUT_AXIS_Y]) > CURSOR_DEAD_ZONE;
   /* L and R double the triggers and L2 and R2 the Event buttons where they are free */
   const bool shoulders_free     = d->service_on_sticks;
   const uint8_t *lightgun       = d->mouse_buttons[INPUT_PORT_LIGHTGUN];
   const uint8_t *lightgun2      = d->mouse_buttons[INPUT_PORT_LIGHTGUN + 1];
   const uint8_t *mouse          = d->mouse_buttons[INPUT_PORT_MOUSE];
   const uint8_t *mouse2         = d->mouse_buttons[INPUT_PORT_MOUSE + 1];
   const uint8_t *joy            = d->joy_buttons[0];
   uint8_t *buttons              = d->mouse_buttons[INPUT_YOKE];
   const bool allow_lightgun2    = allow_lightgun && d->port2_lightgun;
   const bool allow_mouse2       = allow_mouse && d->port2_mouse;

   switch (mode)
   {
      case STAR_WARS_INPUT_ANALOG_STICKS:
         d->yoke_source = INPUT_POINTER_STICK;
         break;
      case STAR_WARS_INPUT_MOUSE:
         d->yoke_source = INPUT_POINTER_MOUSE;
         break;
      case STAR_WARS_INPUT_LIGHTGUN:
         d->yoke_source = lightgun_valid ? INPUT_POINTER_LIGHTGUN : INPUT_POINTER_MOUSE;
         break;
      default:
         if (lightgun_valid && (d->lightgun_moved[0] || lightgun[0] || lightgun[2]))
            d->yoke_source = INPUT_POINTER_LIGHTGUN;
         else if (mouse_moved)
            d->yoke_source = INPUT_POINTER_MOUSE;
         else if (stick_moved)
            d->yoke_source = INPUT_POINTER_STICK;
         break;
   }

   if (d->yoke_source == INPUT_POINTER_STICK)
   {
      d->yoke_x  = d->x + (int)(scale_axis(d->joy_axes[0][INPUT_AXIS_X], d->width) + 0.5f);
      d->yoke_y  = d->y + (int)(scale_axis(d->joy_axes[0][INPUT_AXIS_Y], d->height) + 0.5f);
   }
   else if (d->yoke_source == INPUT_POINTER_MOUSE)
   {
      d->yoke_x += d->mouse_dx[0];
      d->yoke_y += d->mouse_dy[0];
   }
   else if (lightgun_valid)
   {
      d->yoke_x  = d->mouse_axes[INPUT_PORT_LIGHTGUN][INPUT_AXIS_X];
      d->yoke_y  = d->mouse_axes[INPUT_PORT_LIGHTGUN][INPUT_AXIS_Y];
   }
   d->yoke_x = clamp(d->yoke_x, d->x, d->x + d->width - 1);
   d->yoke_y = clamp(d->yoke_y, d->y, d->y + d->height - 1);

   /* The Upright cabinet has the horizontal range the other way round */
   d->mouse_axes[INPUT_YOKE][INPUT_AXIS_X] = (int16_t)
      (g_star_wars_invert_x && g_options.star_wars_upright_x_inversion
       ? d->x + (d->x + d->width - 1 - d->yoke_x) : d->yoke_x);
   d->mouse_axes[INPUT_YOKE][INPUT_AXIS_Y] = (int16_t)d->yoke_y;

   buttons[0] = (allow_lightgun && lightgun[0]) || (allow_mouse && mouse[0])
      || (allow_stick && (joy[0] || (shoulders_free && joy[4])));
   buttons[2] = (allow_lightgun && lightgun[2]) || (allow_mouse && mouse[2])
      || (allow_stick && (joy[1] || (shoulders_free && joy[6])));
   buttons[3] = (allow_lightgun2 && lightgun2[0]) || (allow_mouse2 && mouse2[0])
      || (allow_stick && (joy[2] || (shoulders_free && joy[5])));
   buttons[4] = (allow_lightgun2 && lightgun2[2]) || (allow_mouse2 && mouse2[2])
      || (allow_stick && (joy[3] || (shoulders_free && joy[7])));
}

/******************************************************************************
 Devices
******************************************************************************/

void input_devices_init(input_devices_t *d)
{
   memset(d, 0, sizeof(*d));
   d->joypad_mask = environ_cb && environ_cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, NULL);
}

bool input_devices_poll(input_devices_t *d, unsigned x, unsigned y,
      unsigned width, unsigned height)
{
   unsigned i;

   if (!input_poll_cb || !input_state_cb)
      return false;
   input_poll_cb();

   d->x      = (int)x;
   d->y      = (int)y;
   d->width  = width ? (int)width : 496;
   d->height = width ? (int)height : 384;
   if (!d->centred)
   {
      d->yoke_x = d->x + d->width / 2;
      d->yoke_y = d->y + d->height / 2;
      for (i = 0; i < 2; i++)
      {
         d->mouse_x[i] = d->yoke_x;
         d->mouse_y[i] = d->yoke_y;
         d->gun_x[i]   = d->yoke_x;
         d->gun_y[i]   = d->yoke_y;
      }
      d->centred = true;
   }

   for (i = 0; i < 2; i++)
   {
      read_mouse(d, i);
      read_lightgun(d, i);
   }
   for (i = 0; i < d->joypads; i++)
      read_joypad(d, i);
   d->lightgun_known = true;
   read_gears(d);
   find_second_pointers(d);
   update_gun(d, 0);
   update_gun(d, 1);
   update_yoke(d);
   return true;
}

/******************************************************************************
 Effects
******************************************************************************/

static uint16_t effect_strength(float force)
{
   const float strength = force < 0.0f ? -force : force;
   return (uint16_t)((strength > 1.0f ? 1.0f : strength) * 65535.0f);
}

/*
 * A pad has two motors, not a wheel with one. As standalone Supermodel does with
 * XInput, the centring and the friction of a wheel, which last for the whole race,
 * are left out, and a constant force counts from 30% on.
 */
void input_devices_effect(input_devices_t *d, unsigned joy, int effect, float force)
{
   unsigned strength;

   if (!d->effects_enabled || !d->set_rumble || joy >= INPUT_NUM_JOYS)
      return;
   switch (effect)
   {
      case DRIVE_EFFECT_STOP:
         d->constant_force[joy] = 0;
         d->vibration[joy]      = 0;
         break;
      case DRIVE_EFFECT_CONSTANT_FORCE:
         d->constant_force[joy] = force > -0.30f && force < 0.30f ? 0 : effect_strength(force);
         break;
      case DRIVE_EFFECT_VIBRATE:
         d->vibration[joy]      = effect_strength(force);
         break;
      default:
         return;
   }
   strength = (unsigned)d->constant_force[joy] + d->vibration[joy];
   if (strength > 0xFFFF)
      strength = 0xFFFF;
   d->set_rumble(joy, RETRO_RUMBLE_STRONG, (uint16_t)strength);
   d->set_rumble(joy, RETRO_RUMBLE_WEAK, (uint16_t)strength);
}

void input_devices_stop_effects(input_devices_t *d)
{
   unsigned joy;
   if (!d->set_rumble)
      return;
   for (joy = 0; joy < INPUT_NUM_JOYS; joy++)
   {
      d->constant_force[joy] = 0;
      d->vibration[joy]      = 0;
      d->set_rumble(joy, RETRO_RUMBLE_STRONG, 0);
      d->set_rumble(joy, RETRO_RUMBLE_WEAK, 0);
   }
}
