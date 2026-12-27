/*
 * Tests of the settings and of what the controls of a cabinet are mapped to
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "CoreOptionsTypes.h"
#include "Game.h"
#include "Inputs/Inputs.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "OSD/Logger.h"
#include "libretroConfig.h"

struct CoreOptions g_options;
bool g_joypad_enabled[2] = { true, true };
bool g_star_wars_invert_x;

static int16_t joypad[2][16];
static int16_t analog[2][3][16];
static int16_t mouse[2][16];
static int16_t lightgun[2][32];
static int16_t keyboard[RETROK_LAST];
static bool same_pointer;           /* port 2 has port 1's */
static unsigned rumble_strength[2];
static unsigned errors;
static unsigned failures;

static void check(bool passed, const char *what, int line)
{
   if (passed)
      return;
   printf("line %d: %s\n", line, what);
   failures++;
}

#define CHECK(x) check(x, #x, __LINE__)

static void poll_input(void) { }

static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
   switch (device)
   {
      case RETRO_DEVICE_JOYPAD:
         return joypad[port][id];
      case RETRO_DEVICE_ANALOG:
         return analog[port][index][id];
      case RETRO_DEVICE_MOUSE:
         return mouse[same_pointer ? 0 : port][id];
      case RETRO_DEVICE_LIGHTGUN:
         return lightgun[same_pointer ? 0 : port][id];
      case RETRO_DEVICE_KEYBOARD:
         return keyboard[id];
      default:
         return 0;
   }
}

static bool set_rumble(unsigned port, enum retro_rumble_effect effect, uint16_t strength)
{
   (void)effect;
   rumble_strength[port] = strength;
   return true;
}

retro_environment_t environ_cb;
retro_input_poll_t input_poll_cb   = poll_input;
retro_input_state_t input_state_cb = input_state;

static void count_error(enum log_level level, const char *format, va_list args)
{
   (void)format;
   (void)args;
   if (level == LOG_LEVEL_ERROR)
      errors++;
}

static void release_all(void)
{
   memset(joypad, 0, sizeof(joypad));
   memset(analog, 0, sizeof(analog));
   memset(mouse, 0, sizeof(mouse));
   memset(lightgun, 0, sizeof(lightgun));
   memset(keyboard, 0, sizeof(keyboard));
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN] = 1;
   lightgun[1][RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN] = 1;
}

static void poll(inputs_t *inputs, unsigned count)
{
   while (count--)
      inputs_poll(inputs, GAME_INPUT_ALL, 0, 0, 400, 300);
}

static void test_config(void)
{
   static const char ini[] =
      "Before = 1 ; a comment\r\n"
      "[ Global ]\n"
      "Text = \"a ; b\" ; c\n"
      "Hex = 0x1F\n"
      "Negative=-5\n"
      "Real = 57.5\n"
      "Yes = On\n"
      "No = off\n"
      "Huge = 99999999999999999999\n"
      "Overridden = 1\n"
      "no assignment\n"
      "= no name\n"
      "[ first, second ]\n"
      "Overridden = 2\n"
      "[ third ]\n"
      "Overridden = 3\n"
      "[]\n"
      "Last = x";
   config_t config;

   config_init(&config);
   errors = 0;
   config_set_ini(&config, ini, "Global", "test");
   CHECK(errors == 2);
   CHECK(config_get_int(&config, "Before", 0) == 1);
   CHECK(!strcmp(config_get(&config, "Text", ""), "a ; b"));
   CHECK(config_get_int(&config, "Hex", 0) == 31);
   CHECK(config_get_int(&config, "Negative", 0) == -5);
   CHECK(config_get_unsigned(&config, "Negative", 0) == (unsigned)-5);
   CHECK(config_get_float(&config, "Real", 0.0f) == 57.5f);
   CHECK(config_get_int(&config, "Real", 0) == 57);
   CHECK(config_get_bool(&config, "Yes", false));
   CHECK(!config_get_bool(&config, "No", true));
   CHECK(config_get_int(&config, "Huge", 0) == 0x7FFFFFFF);
   CHECK(config_get_int(&config, "Overridden", 0) == 1);
   CHECK(!strcmp(config_get(&config, "Last", ""), "x"));
   CHECK(config_get_int(&config, "Missing", 7) == 7);
   CHECK(!config_has(&config, "no assignment"));
   config_set_ini(&config, ini, "second", NULL);
   CHECK(errors == 2);
   CHECK(config_get_int(&config, "Overridden", 0) == 2);
   CHECK(config_get_int(&config, "Before", 0) == 1);
   config_set_float(&config, "Real", 57.52416f);
   CHECK(config_get_float(&config, "Real", 0.0f) == 57.52416f);
   config_free(&config);
}

static void test_mappings(void)
{
   config_t config;
   inputs_t inputs;

   release_all();
   config_init(&config);
   config_set(&config, "InputPunch", "KEY_A, JOY1_BUTTON1");
   config_set(&config, "InputKick", "KEY_A+JOY2_BUTTON2");
   config_set(&config, "InputGuard", "KEY_A+!KEY_SHIFT");
   config_set(&config, "InputEscape", "NONE,KEY2_A,JOY7_UP,JOY1_SLIDER1_POS,B");
   config_set(&config, "InputJump", "joy_xaxis_neg");
   config_set(&config, "InputBeat", "NO_SUCH_THING");
   config_set(&config, "InputShift", "JOY1_XAXIS");       /* a whole axis is no switch */
   config_set(&config, "InputAccelerator", "KEY_UP,JOY1_RZAXIS_POS");
   config_set(&config, "InputSteeringLeft", "KEY_LEFT");
   config_set(&config, "InputSteering", "JOY1_XAXIS");
   inputs_init(&inputs);
   errors = 0;
   inputs_load(&inputs, &config);
   CHECK(errors == 2);
   CHECK(inputs.steering.value == 0x80);

   keyboard[RETROK_a] = 1;
   poll(&inputs, 1);
   CHECK(inputs.punch[0].value && INPUT_PRESSED(inputs.punch[0]));
   CHECK(!inputs.kick[0].value);
   CHECK(inputs.guard[0].value);
   CHECK(!inputs.escape[0].value);
   joypad[1][RETRO_DEVICE_ID_JOYPAD_A] = 1;
   keyboard[RETROK_RSHIFT]             = 1;
   keyboard[RETROK_b]                  = 1;
   analog[1][0][0]                     = -30000;
   poll(&inputs, 1);
   CHECK(inputs.punch[0].value && !INPUT_PRESSED(inputs.punch[0]));
   CHECK(inputs.kick[0].value);
   CHECK(!inputs.guard[0].value);
   CHECK(inputs.escape[0].value);
   CHECK(inputs.jump.value);

   /* A key takes some polls to be a pedal pressed all the way, and back */
   release_all();
   keyboard[RETROK_UP] = 1;
   poll(&inputs, 1);
   CHECK(inputs.accelerator.value > 0 && inputs.accelerator.value < 0xFF);
   poll(&inputs, 3);
   CHECK(inputs.accelerator.value == 0xFF);
   inputs_load(&inputs, &config);
   CHECK(inputs.accelerator.value == 0xFF);
   poll(&inputs, 4);
   keyboard[RETROK_UP] = 0;
   poll(&inputs, 1);
   CHECK(inputs.accelerator.value > 0 && inputs.accelerator.value < 0xFF);
   poll(&inputs, 8);
   CHECK(!inputs.accelerator.value);

   /* The ends and the dead zone of a stick; the key of one half goes first */
   analog[0][0][0] = 32767;
   poll(&inputs, 1);
   CHECK(inputs.steering.value == 0xFF);
   analog[0][0][0] = -32768;
   poll(&inputs, 1);
   CHECK(inputs.steering.value == 0);
   analog[0][0][0] = 900;
   poll(&inputs, 1);
   CHECK(inputs.steering.value == 0x80);
   analog[0][0][0] = 32767;
   keyboard[RETROK_LEFT] = 1;
   poll(&inputs, 4);
   CHECK(inputs.steering.value == 0);

   inputs_free(&inputs);
   config_free(&config);
}

static void test_layouts(void)
{
   config_t config;
   inputs_t inputs;

   release_all();
   config_init(&config);
   g_options.driving_layout = DRIVING_LAYOUT_H_GATE;
   config_set_defaults(&config);
   config_apply_layouts(&config, GAME_INPUT_VEHICLE | GAME_INPUT_SHIFT4);
   inputs_init(&inputs);
   errors = 0;
   inputs_load(&inputs, &config);
   CHECK(!errors);

   /* The gears of the lever stay, the shoulders shift from there */
   CHECK(inputs.gear_shift4.value == 1);
   analog[0][RETRO_DEVICE_INDEX_ANALOG_RIGHT][RETRO_DEVICE_ID_ANALOG_X] = 20000;
   analog[0][RETRO_DEVICE_INDEX_ANALOG_RIGHT][RETRO_DEVICE_ID_ANALOG_Y] = -20000;
   poll(&inputs, 1);
   CHECK(inputs.gear_shift4.value == 3);
   release_all();
   poll(&inputs, 1);
   CHECK(inputs.gear_shift4.value == 3);
   joypad[0][RETRO_DEVICE_ID_JOYPAD_R] = 1;
   poll(&inputs, 3);
   CHECK(inputs.gear_shift4.value == 4);

   /* Pads whose triggers are buttons only */
   joypad[0][RETRO_DEVICE_ID_JOYPAD_R2] = 1;
   poll(&inputs, 1);
   CHECK(inputs.accelerator.value == 0xFF);

   /* A port without a device has nothing */
   g_joypad_enabled[0] = false;
   poll(&inputs, 1);
   CHECK(!inputs.accelerator.value);
   g_joypad_enabled[0] = true;

   /* Effects go to the pad the wheel is mapped to */
   inputs.devices.set_rumble = set_rumble;
   inputs_effect(&inputs, &inputs.steering, DRIVE_EFFECT_VIBRATE, 1.0f);
   CHECK(!rumble_strength[0]);
   inputs.devices.effects_enabled = true;
   inputs_effect(&inputs, &inputs.steering, DRIVE_EFFECT_VIBRATE, 1.0f);
   CHECK(rumble_strength[0] == 0xFFFF && !rumble_strength[1]);
   inputs_effect(&inputs, &inputs.steering, DRIVE_EFFECT_STOP, 0.0f);
   inputs_effect(&inputs, &inputs.steering, DRIVE_EFFECT_CONSTANT_FORCE, -0.2f);
   CHECK(!rumble_strength[0]);
   inputs_effect(&inputs, &inputs.steering, DRIVE_EFFECT_CONSTANT_FORCE, -0.5f);
   CHECK(rumble_strength[0] == 0x7FFF);
   input_devices_stop_effects(&inputs.devices);
   CHECK(!rumble_strength[0]);

   inputs_free(&inputs);
   config_free(&config);
}

static void test_guns(void)
{
   config_t config;
   inputs_t inputs;

   release_all();
   config_init(&config);
   g_options.gun_input                = GUN_INPUT_HYBRID;
   g_options.star_wars_input          = STAR_WARS_INPUT_HYBRID;
   g_options.offscreen_trigger_reload = true;
   config_set_defaults(&config);
   config_apply_layouts(&config, GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2);
   config_set(&config, "InputAutoTrigger", "1");
   inputs_init(&inputs);
   inputs_load(&inputs, &config);

   /* One pointer on both ports is player 1's */
   same_pointer = true;
   mouse[0][RETRO_DEVICE_ID_MOUSE_X]    = 50;
   mouse[0][RETRO_DEVICE_ID_MOUSE_LEFT] = 1;
   poll(&inputs, 1);
   CHECK(inputs.analog_gun_x[0].value > 0x80 && inputs.analog_gun_x[1].value == 0x80);
   CHECK(inputs.analog_trigger_left[0].value && !inputs.analog_trigger_left[1].value);
   same_pointer = false;
   mouse[1][RETRO_DEVICE_ID_MOUSE_LEFT] = 1;
   mouse[0][RETRO_DEVICE_ID_MOUSE_LEFT] = 0;
   poll(&inputs, 1);
   CHECK(!inputs.analog_trigger_left[0].value && inputs.analog_trigger_left[1].value);

   /* The light gun has the cursor once it is moved */
   release_all();
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN] = 0;
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_SCREEN_X]     = -32767;
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_SCREEN_Y]     = 32767;
   poll(&inputs, 1);
   CHECK(inputs.analog_gun_x[0].value == 0 && inputs.analog_gun_y[0].value == 0);

   /* The second button is a second trigger, or a shot off the screen */
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_RELOAD] = 1;
   poll(&inputs, 1);
   CHECK(!inputs.analog_trigger_left[0].value && inputs.analog_trigger_right[0].value);
   inputs.devices.gun_reloads_offscreen = true;
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_RELOAD]       = 0;
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_TRIGGER]      = 1;
   poll(&inputs, 1);
   CHECK(inputs.analog_trigger_left[0].value && !inputs.analog_trigger_right[0].value);
   lightgun[0][RETRO_DEVICE_ID_LIGHTGUN_IS_OFFSCREEN] = 1;
   poll(&inputs, 1);
   CHECK(!inputs.analog_trigger_left[0].value && inputs.analog_trigger_right[0].value);

   /* The trigger comes by itself some time after the gun is off the screen */
   release_all();
   poll(&inputs, 20);
   joypad[0][RETRO_DEVICE_ID_JOYPAD_A] = 1;
   poll(&inputs, 1);
   CHECK(inputs.trigger_offscreen[0] && !inputs.trigger[0].value);
   poll(&inputs, 7);
   CHECK(inputs.trigger_offscreen[0] && inputs.trigger[0].value);
   poll(&inputs, 4);
   CHECK(!inputs.trigger_offscreen[0] && !inputs.trigger[0].value);

   inputs_free(&inputs);
   config_free(&config);
}

static uint8_t state[16384];

static void save(const inputs_t *inputs)
{
   blockfile_t file;
   blockfile_open_write(&file, state, sizeof(state));
   inputs_save_state(inputs, &file);
   CHECK(blockfile_finish(&file));
}

static void load(inputs_t *inputs)
{
   blockfile_t file;
   blockfile_open_read(&file, state, sizeof(state));
   inputs_load_state(inputs, &file);
   CHECK(!file.error);
}

/* Test is R3 while L3 is held, and neither of them does it alone */
static void test_service(void)
{
   config_t config;
   inputs_t inputs;
   unsigned port;

   release_all();
   config_init(&config);
   config_set_defaults(&config);
   config_apply_layouts(&config, GAME_INPUT_VEHICLE);
   inputs_init(&inputs);
   inputs_load(&inputs, &config);
   inputs.devices.service_on_sticks = true;
   for (port = 0; port < 2; port++)
   {
      int16_t *buttons = joypad[port];

      buttons[RETRO_DEVICE_ID_JOYPAD_L3] = 1;
      poll(&inputs, 2);
      CHECK(!inputs.test[port].value && !inputs.service[port].value);
      buttons[RETRO_DEVICE_ID_JOYPAD_R3] = 1;
      poll(&inputs, 1);
      CHECK(inputs.test[port].value && !inputs.service[port].value);
      CHECK(!inputs.test[!port].value && !inputs.service[!port].value);
      save(&inputs);

      /* It stays what it is until R3 is let go */
      buttons[RETRO_DEVICE_ID_JOYPAD_L3] = 0;
      poll(&inputs, 1);
      CHECK(inputs.test[port].value && !inputs.service[port].value);
      buttons[RETRO_DEVICE_ID_JOYPAD_R3] = 0;
      poll(&inputs, 1);
      CHECK(!inputs.test[port].value && !inputs.service[port].value);
      buttons[RETRO_DEVICE_ID_JOYPAD_R3] = 1;
      poll(&inputs, 1);
      buttons[RETRO_DEVICE_ID_JOYPAD_L3] = 1;
      poll(&inputs, 1);
      CHECK(!inputs.test[port].value && inputs.service[port].value);

      /* Also from a state */
      buttons[RETRO_DEVICE_ID_JOYPAD_L3] = 0;
      load(&inputs);
      poll(&inputs, 1);
      CHECK(inputs.test[port].value && !inputs.service[port].value);
      buttons[RETRO_DEVICE_ID_JOYPAD_R3] = 0;
      poll(&inputs, 1);
   }

   /* The shoulders do it alone */
   inputs.devices.service_on_sticks = false;
   joypad[0][RETRO_DEVICE_ID_JOYPAD_L] = 1;
   poll(&inputs, 1);
   CHECK(inputs.test[0].value && !inputs.service[0].value);

   inputs_free(&inputs);
   config_free(&config);
   release_all();
}

/* The next poll goes on from a state: the gear, a wheel that a key turns and a cursor that a
 * stick moves. A frame can be run any number of times. */
static void test_state(void)
{
   config_t config;
   inputs_t inputs, other;
   uint16_t steering, gun;

   config_init(&config);
   config_set(&config, "InputSteeringLeft", "KEY_LEFT");
   config_set(&config, "InputGearShiftUp", "KEY_UP");
   config_set(&config, "InputAnalogGunX", "MOUSE5_XAXIS");
   inputs_init(&inputs);
   inputs_init(&other);
   inputs_load(&inputs, &config);
   inputs_load(&other, &config);
   release_all();

   keyboard[RETROK_UP]                      = 1;
   keyboard[RETROK_LEFT]                    = 1;
   analog[0][0][RETRO_DEVICE_ID_ANALOG_X]   = 32767;
   poll(&inputs, 2);
   CHECK(inputs.gear_shift4.value == 2);
   save(&inputs);
   poll(&inputs, 1);
   steering = inputs.steering.value;
   gun      = inputs.analog_gun_x[0].value;
   CHECK(inputs.gear_shift4.value == 2 && steering > 0 && steering < 0x80 && gun > 0x80 && gun < 0xFF);
   poll(&inputs, 1);
   CHECK(inputs.steering.value < steering && inputs.analog_gun_x[0].value > gun);
   load(&inputs);
   poll(&inputs, 1);
   CHECK(inputs.steering.value == steering && inputs.analog_gun_x[0].value == gun);
   CHECK(inputs.gear_shift4.value == 2);

   /* One that has not been polled yet */
   load(&other);
   poll(&other, 1);
   CHECK(other.steering.value == steering && other.analog_gun_x[0].value == gun);
   CHECK(other.gear_shift4.value == 2);

   inputs_free(&inputs);
   inputs_free(&other);
   config_free(&config);
   release_all();
}

int main(void)
{
   SetLogSink(count_error);
   test_config();
   test_mappings();
   test_layouts();
   test_service();
   test_guns();
   test_state();
   printf(failures ? "%u failures\n" : "inputs: ok\n", failures);
   return failures != 0;
}
