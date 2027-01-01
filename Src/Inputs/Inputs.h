#ifndef INCLUDED_INPUTS_H
#define INCLUDED_INPUTS_H

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>
#include <retro_common_api.h>

#include "BlockFile.h"
#include "Inputs/InputDevices.h"
#include "Util/Config.h"

RETRO_BEGIN_DECLS

/*
 * A control of a cabinet. Its value is one of a switch (0 or 1), of a pedal and
 * the like, from 0 when it is not used, or of an axis with a centre.
 */
typedef struct input
{
   uint16_t value;
   uint16_t previous;       /* at the poll before */
   uint16_t first_term;     /* what it is mapped to */
   uint16_t num_terms;
} input_t;

typedef struct inputs
{
   /* The emulator's own */
   input_t ui_exit;
   input_t ui_reset;
   input_t ui_pause;
   input_t ui_save_state;
   input_t ui_change_slot;
   input_t ui_load_state;
   input_t ui_music_vol_up;
   input_t ui_music_vol_down;
   input_t ui_sound_vol_up;
   input_t ui_sound_vol_down;
   input_t ui_clear_nvram;
   input_t ui_select_crosshairs;
   input_t ui_screenshot;

   /* Every game */
   input_t start[2];
   input_t coin[2];
   input_t service[2];
   input_t test[2];

   /* Joysticks (players 1 and 2) */
   input_t up[2];
   input_t down[2];
   input_t left[2];
   input_t right[2];

   /* Fighting games */
   input_t punch[2];
   input_t kick[2];
   input_t guard[2];
   input_t escape[2];

   /* All of players 3 to 6, with the four buttons that the first two have */
   input_t more_start[4];
   input_t more_coin[4];
   input_t more_up[4];
   input_t more_down[4];
   input_t more_left[4];
   input_t more_right[4];
   input_t more_buttons[4][4];

   /* Spikeout */
   input_t shift;
   input_t beat;
   input_t charge;
   input_t jump;

   /* Soccer games */
   input_t short_pass[2];
   input_t long_pass[2];
   input_t shoot[2];

   /* Vehicles; the parts of an axis are inputs too */
   input_t steering_left;
   input_t steering_right;
   input_t steering;
   input_t accelerator;
   input_t brake;
   input_t gear_shift_up;
   input_t gear_shift_down;

   /* 4-speed shifter: the value of gear_shift4 is 0 for neutral, else the gear */
   input_t gear_shift[4];
   input_t gear_shift_neutral;
   input_t gear_shift4;

   /* View buttons: VR1 red, VR2 blue, VR3 yellow, VR4 green */
   input_t vr[4];
   input_t view_change;
   input_t hand_brake;

   /* Of a second player at another wheel, with three buttons */
   input_t steering2_left;
   input_t steering2_right;
   input_t steering2;
   input_t accelerator2;
   input_t brake2;
   input_t gear_shift2_up;
   input_t gear_shift2_down;
   input_t vr_second[3];

   /* Harley Davidson */
   input_t rear_brake;
   input_t music_select;

   /* Twin joysticks: what one stick can do of both, then each (1 left, 2 right) */
   input_t twin_joy_turn_left;
   input_t twin_joy_turn_right;
   input_t twin_joy_forward;
   input_t twin_joy_reverse;
   input_t twin_joy_strafe_left;
   input_t twin_joy_strafe_right;
   input_t twin_joy_jump;
   input_t twin_joy_crouch;
   input_t twin_joy_left1;
   input_t twin_joy_left2;
   input_t twin_joy_right1;
   input_t twin_joy_right2;
   input_t twin_joy_up1;
   input_t twin_joy_up2;
   input_t twin_joy_down1;
   input_t twin_joy_down2;
   input_t twin_joy_shot1;
   input_t twin_joy_shot2;
   input_t twin_joy_turbo1;
   input_t twin_joy_turbo2;

   /* Analog joystick */
   input_t analog_joy_left;
   input_t analog_joy_right;
   input_t analog_joy_up;
   input_t analog_joy_down;
   input_t analog_joy_x;
   input_t analog_joy_y;
   input_t analog_joy_trigger1;
   input_t analog_joy_trigger2;
   input_t analog_joy_event1;
   input_t analog_joy_event2;

   /* With it, for aeroplanes: the position of the throttle, and what moves it from there */
   input_t throttle;
   input_t throttle_up;
   input_t throttle_down;
   input_t flight_view[4];

   /* and that of a second player */
   input_t analog_joy2_left;
   input_t analog_joy2_right;
   input_t analog_joy2_up;
   input_t analog_joy2_down;
   input_t analog_joy2_x;
   input_t analog_joy2_y;
   input_t analog_joy2_trigger1;
   input_t analog_joy2_trigger2;
   input_t throttle2_up;
   input_t throttle2_down;

   /* Light guns (players 1 and 2) */
   input_t gun_left[2];
   input_t gun_right[2];
   input_t gun_up[2];
   input_t gun_down[2];
   input_t gun_x[2];
   input_t gun_y[2];
   input_t gun_trigger[2];
   input_t gun_offscreen[2];
   input_t trigger[2];
   input_t gun_pedal;

   /* Analog guns (players 1 and 2) */
   input_t analog_gun_left[2];
   input_t analog_gun_right[2];
   input_t analog_gun_up[2];
   input_t analog_gun_down[2];
   input_t analog_gun_x[2];
   input_t analog_gun_y[2];
   input_t analog_trigger_left[2];
   input_t analog_trigger_right[2];

   /* Ski Champ */
   input_t ski_left;
   input_t ski_right;
   input_t ski_up;
   input_t ski_down;
   input_t ski_x;
   input_t ski_y;
   input_t ski_poll_left;
   input_t ski_poll_right;
   input_t ski_select1;
   input_t ski_select2;
   input_t ski_select3;

   /* Magical Truck Adventure */
   input_t magical_lever_up1;
   input_t magical_lever_down1;
   input_t magical_lever_up2;
   input_t magical_lever_down2;
   input_t magical_lever1;
   input_t magical_lever2;
   input_t magical_pedal1;
   input_t magical_pedal2;

   /* Sega Bass Fishing */
   input_t fishing_rod_left;
   input_t fishing_rod_right;
   input_t fishing_rod_up;
   input_t fishing_rod_down;
   input_t fishing_stick_left;
   input_t fishing_stick_right;
   input_t fishing_stick_up;
   input_t fishing_stick_down;
   input_t fishing_rod_x;
   input_t fishing_rod_y;
   input_t fishing_reel;
   input_t fishing_stick_x;
   input_t fishing_stick_y;
   input_t fishing_cast;
   input_t fishing_select;
   input_t fishing_tension;

   /* What follows is no input */
   input_devices_t      devices;
   struct input_term   *terms;         /* what the inputs are mapped to */
   struct input_part   *parts;         /* the parts of devices these are */
   struct input_source *sources;       /* and one of each for every device */
   size_t               num_terms;
   size_t               num_parts;
   size_t               num_sources;
   uint16_t             trigger_offscreen[2];
   uint8_t              offscreen_count[2];
   bool                 auto_trigger[2];
} inputs_t;

/* If a switch was off at the poll before and is on now */
#define INPUT_PRESSED(input) (!(input).previous && (input).value)

void inputs_init(inputs_t *inputs);
void inputs_free(inputs_t *inputs);

/*
 * Maps the inputs to devices as the settings have it: Input and the name of the
 * input is a list with commas of what it is mapped to, the first that is used
 * counting. With + between, all of them have to be, with ! one must not. If it is
 * called again the values stay what they are.
 */
void inputs_load(inputs_t *inputs, const config_t *config);

/*
 * Reads the devices, then sets the values of the inputs a game has (enum
 * game_inputs) and of the emulator's own. The rectangle is where the picture of
 * the game is for what points at it.
 */
bool inputs_poll(inputs_t *inputs, uint32_t game_inputs, unsigned x, unsigned y,
      unsigned width, unsigned height);

/*
 * What the next poll goes on from, as a block of a save state: gears, how far keys have moved
 * something, and cursors. The size does not depend on what the inputs are mapped to.
 */
#define INPUTS_STATE_BLOCK  "Libretro Inputs"
/* These came later */
#define INPUTS_WHEEL2_BLOCK "Libretro Inputs, Wheel 2"
#define INPUTS_LEVER2_BLOCK "Libretro Inputs, Lever 2"
#define INPUTS_PLAYERS_BLOCK "Libretro Inputs, Players 3 to 6"
void inputs_save_state(const inputs_t *inputs, blockfile_t *file);
void inputs_load_state(inputs_t *inputs, blockfile_t *file);

/* Has the devices the input is mapped to make an effect of the drive board (enum
 * drive_effect) */
void inputs_effect(inputs_t *inputs, const input_t *input, int effect, float force);

RETRO_END_DECLS

#endif  /* INCLUDED_INPUTS_H */
