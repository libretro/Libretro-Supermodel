#ifndef INCLUDED_INPUTDEVICES_H
#define INCLUDED_INPUTDEVICES_H

#include <stdint.h>

#include <boolean.h>
#include <libretro.h>

RETRO_BEGIN_DECLS

/*
 * The devices inputs are mapped to: joypads JOY1 to JOY6, and seven mice.
 *
 *   MOUSE1, MOUSE2: the mice of the ports
 *   MOUSE3, MOUSE4: their light guns
 *   MOUSE5, MOUSE6: the gun cursors of the players, from what Gun Input Mode says
 *   MOUSE7:         the yoke of Star Wars Trilogy, from light gun, mouse or stick
 */
#define INPUT_NUM_JOYS     6
#define INPUT_NUM_MICE     7
#define INPUT_JOY_AXES     6    /* left stick, L2; right stick, R2 */
#define INPUT_JOY_BUTTONS  32
#define INPUT_MOUSE_AXES   3
#define INPUT_MOUSE_BUTTONS 5

enum input_mouse
{
   INPUT_PORT_MOUSE    = 0,
   INPUT_PORT_LIGHTGUN = 2,
   INPUT_GUN_CURSOR    = 4,
   INPUT_YOKE          = 6
};

enum input_axis
{
   INPUT_AXIS_X = 0,
   INPUT_AXIS_Y,
   INPUT_AXIS_Z,
   INPUT_AXIS_RX,
   INPUT_AXIS_RY,
   INPUT_AXIS_RZ
};

/* The buttons of a joypad past the first ten, B A Y X L R L2 R2 START SELECT */
enum input_joy_button
{
   INPUT_JOY_BUTTON_STICK   = 10,  /* up, down, left, right: D-Pad or left stick */
   INPUT_JOY_BUTTON_GEAR    = 16,  /* the gears of the H-pattern layout */
   INPUT_JOY_BUTTON_SERVICE = 20,  /* test, service, and the second ones */
   INPUT_JOY_BUTTON_DPAD    = 24   /* up, down, left, right */
};

/* What a mouse or a light gun is used for that has more than one thing */
enum input_pointer_source
{
   INPUT_POINTER_STICK = 0,
   INPUT_POINTER_MOUSE,
   INPUT_POINTER_LIGHTGUN
};

typedef struct input_devices
{
   /* What the inputs are read from */
   int16_t  joy_axes[INPUT_NUM_JOYS][INPUT_JOY_AXES];
   int16_t  mouse_axes[INPUT_NUM_MICE][INPUT_MOUSE_AXES];
   uint8_t  joy_buttons[INPUT_NUM_JOYS][INPUT_JOY_BUTTONS];
   uint8_t  mouse_buttons[INPUT_NUM_MICE][INPUT_MOUSE_BUTTONS]; /* left, middle, right, X1, X2 */
   int8_t   mouse_wheel[INPUT_NUM_MICE];                        /* 1 is up, -1 is down */

   /* Where the picture of the game is */
   int      x;
   int      y;
   int      width;
   int      height;

   int      mouse_x[2];
   int      mouse_y[2];
   int      mouse_dx[2];
   int      mouse_dy[2];
   int      gun_x[2];
   int      gun_y[2];
   int      yoke_x;
   int      yoke_y;
   int      yoke_source;            /* enum input_pointer_source */
   int16_t  lightgun_x[2];          /* as the frontend has it */
   int16_t  lightgun_y[2];
   uint8_t  lightgun_offscreen[2];
   uint8_t  lightgun_trigger[2];
   uint8_t  lightgun_aux_a[2];
   uint8_t  lightgun_reload[2];
   uint8_t  lightgun_valid[2];      /* it points at the screen */
   uint8_t  lightgun_moved[2];
   bool     centred;                /* the cursors have been put in the centre */
   bool     lightgun_known;         /* there was a position before */
   bool     port2_mouse;            /* the one of port 2 is one of its own */
   bool     port2_lightgun;
   bool     joypad_mask;            /* the frontend has all buttons in one call */

   /* The effects of the drive board, on both motors of a pad */
   retro_set_rumble_state_t set_rumble;
   uint16_t constant_force[INPUT_NUM_JOYS];
   uint16_t vibration[INPUT_NUM_JOYS];

   /* Set from outside */
   unsigned joypads;                /* that the game has players for, no others are read */
   bool     effects_enabled;
   bool     service_on_sticks;      /* L3 with R3 is test and R3 service, not L and R */
   bool     gun_reloads_offscreen;  /* The Lost World: the second button of a gun is a
                                     * shot off the screen, not a second trigger */
} input_devices_t;

void input_devices_init(input_devices_t *devices);

bool input_devices_poll(input_devices_t *devices, unsigned x, unsigned y,
      unsigned width, unsigned height);

/* The codes of a key by its name, two for SHIFT, CTRL and ALT and else one and 0.
 * False if it is no name of a key. Both are 0 for a key no keyboard has here. */
bool input_devices_find_key(const char *name, uint16_t codes[2]);
bool input_devices_key(const uint16_t codes[2]);

/* An effect of the drive board (enum drive_effect) on a joypad */
void input_devices_effect(input_devices_t *devices, unsigned joy, int effect, float force);
void input_devices_stop_effects(input_devices_t *devices);

RETRO_END_DECLS

#endif  /* INCLUDED_INPUTDEVICES_H */
