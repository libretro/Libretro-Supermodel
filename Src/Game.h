#ifndef INCLUDED_GAME_H
#define INCLUDED_GAME_H

#include <stdint.h>

#include <boolean.h>

/*
 * How the channels of the DSB and of the two SCSPs go to the speakers, with the
 * first being what the first SCSP and the DSB play and the second the other SCSP
 */
enum game_audio
{
   GAME_AUDIO_MONO = 0,             /* everything on one channel */
   GAME_AUDIO_STEREO_LR,            /* left and right (most common) */
   GAME_AUDIO_STEREO_RL,            /* right and left */
   GAME_AUDIO_QUAD_1_FLR_2_RLR,     /* front left, right; rear left, right */
   GAME_AUDIO_QUAD_1_FRL_2_RRL,     /* front right, left; rear right, left */
   GAME_AUDIO_QUAD_1_RLR_2_FLR,     /* rear left, right; front left, right */
   GAME_AUDIO_QUAD_1_RRL_2_FRL,     /* rear right, left; front right, left */
   GAME_AUDIO_QUAD_1_LR_2_FR_MIX    /* left and right; one channel to the front, one to the rear */
};

/* The controls a game has */
enum game_inputs
{
   GAME_INPUT_UI              = 0,          /* the emulator's own, which no game has */
   GAME_INPUT_COMMON          = 0x00000001, /* coins, service, test */
   GAME_INPUT_VEHICLE         = 0x00000002,
   GAME_INPUT_JOYSTICK1       = 0x00000004,
   GAME_INPUT_JOYSTICK2       = 0x00000008,
   GAME_INPUT_FIGHTING        = 0x00000010,
   GAME_INPUT_VR4             = 0x00000020, /* four VR view buttons */
   GAME_INPUT_VIEWCHANGE      = 0x00000040, /* a single view change button */
   GAME_INPUT_SHIFT4          = 0x00000080, /* 4-speed shifter */
   GAME_INPUT_SHIFTUPDOWN     = 0x00000100,
   GAME_INPUT_HANDBRAKE       = 0x00000200,
   GAME_INPUT_HARLEY          = 0x00000400,
   GAME_INPUT_GUN1            = 0x00000800,
   GAME_INPUT_GUN2            = 0x00001000,
   GAME_INPUT_ANALOG_JOYSTICK = 0x00002000,
   GAME_INPUT_TWIN_JOYSTICKS  = 0x00004000,
   GAME_INPUT_SOCCER          = 0x00008000,
   GAME_INPUT_SPIKEOUT        = 0x00010000,
   GAME_INPUT_ANALOG_GUN1     = 0x00020000,
   GAME_INPUT_ANALOG_GUN2     = 0x00040000,
   GAME_INPUT_SKI             = 0x00080000,
   GAME_INPUT_MAGTRUCK        = 0x00100000,
   GAME_INPUT_FISHING         = 0x00200000,
   GAME_INPUT_THROTTLE        = 0x00400000, /* a lever */
   GAME_INPUT_ANALOG_JOYSTICK2 = 0x00800000, /* of a second player */
   GAME_INPUT_FLIGHT_VIEW4    = 0x01000000, /* four view buttons of an aeroplane */
   GAME_INPUT_GUN_PEDAL       = 0x02000000, /* to come out of cover */
   GAME_INPUT_TWO_STICKS      = 0x04000000, /* both analog joysticks are of one player */
   GAME_INPUT_VEHICLE2        = 0x08000000, /* the wheel of a second player */
   GAME_INPUT_THROTTLE2       = 0x10000000, /* and a lever */
   GAME_INPUT_PLAYERS4        = 0x20000000, /* players 3 and 4 */
   GAME_INPUT_PLAYERS6        = 0x40000000, /* and 5 and 6 */
   GAME_INPUT_ALL             = 0x7FFFFFFF
};

/* What Games.xml says of a game. No game has all of it zero. */
typedef struct game
{
   uint32_t encryption_key;
   uint32_t inputs;         /* enum game_inputs */
   unsigned year;
   int      audio;          /* enum game_audio */
   int      drive_board;    /* enum drive_board_type */
   char     name[64];
   char     parent[64];     /* empty if the game is not a variant of another */
   char     title[128];
   char     version[128];
   char     manufacturer[64];
   char     stepping[8];
   char     mpeg_board[16]; /* empty without one */
   bool     netboard_present;
} game_t;

#endif  /* INCLUDED_GAME_H */
