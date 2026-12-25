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
 * nvram_settings.c
 *
 * The settings of the games in their NVRAM.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "nvram_settings.h"

enum nvram_family
{
   FAMILY_NONE = -1,
   FAMILY_BASS,
   FAMILY_DAYTONA2,
   FAMILY_DIRT_DEVILS,
   FAMILY_ECA,
   FAMILY_FIGHTING_VIPERS2,
   FAMILY_HARLEY,
   FAMILY_LAMACHIN,
   FAMILY_LE_MANS24,
   FAMILY_LOST_WORLD,
   FAMILY_MAG_TRUCK,
   FAMILY_OCEAN_HUNTER,
   FAMILY_SCUD,
   FAMILY_SKI_CHAMP,
   FAMILY_SPIKEOUT,
   FAMILY_SEGA_RALLY2,
   FAMILY_STAR_WARS,
   FAMILY_VIRTUA_FIGHTER3,
   FAMILY_VIRTUAL_ON2,
   FAMILY_VS2,
   FAMILY_VS298,
   FAMILY_VS299,
   FAMILIES
};

/******************************************************************************
 The games
******************************************************************************/

const nvram_game_t nvram_games[] =
{
   { "bassdx", NULL, { "export", "normal" } },
   { "getbassdx", "bassdx", { "export", "normal" } },
   { "getbassur", "bassdx", { "export", "normal" } },
   { "getbass", "bassdx", { "export", "medium_hard" } },
   { "daytona2", NULL, { "export", "normal", "single", "1", "twin", NULL, NULL, NULL, "dennis" } },
   { "dayto2pe", "daytona2", { "export", "normal", "single", "1", "twin", NULL, NULL, NULL, "mitsuyoshi" } },
   { "dirtdvls", NULL, { "export", "level_9", "no_link", "1" } },
   { "dirtdvlsu", "dirtdvls", { "export", "level_9", "no_link", "1" } },
   { "dirtdvlsau", "dirtdvls", { "export", "level_9", "no_link", "1" } },
   { "dirtdvlsj", "dirtdvls", { "export", "level_9", "no_link", "1" } },
   { "dirtdvlsg", "dirtdvls", { "export", "level_9", "no_link", "1" } },
   { "eca", NULL, { NULL, "normal" } },
   { "ecau", "eca", { NULL, "normal" } },
   { "ecaj", "eca", { NULL, "normal" } },
   { "fvipers2", NULL, { "export", "normal" } },
   { "fvipers2o", "fvipers2", { "export", "normal" } },
   { "harley", NULL, { "export", "normal", "stand_alone", "1", "deluxe" } },
   { "harleya", "harley", { "export", "normal", "stand_alone", "1", "deluxe" } },
   { "lamachin", NULL,
      { "export", "level_5", NULL, NULL, "standard", NULL, NULL, NULL, NULL, NULL, NULL, "disabled" } },
   { "lemans24", NULL, { "export", "level_8", "no_link", "1", "twin_lemans", "none" } },
   { "lostwsga", NULL,
      { "export", "level_8", NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, "disabled" } },
   { "magtruck", NULL, { "export", "level_8", NULL, NULL, NULL, NULL, NULL, "off" } },
   { "oceanhun", NULL,
      { "export", "normal", NULL, NULL, "deluxe", NULL, NULL, NULL, NULL, NULL, NULL, "disabled" } },
   { "oceanhuna", "oceanhun",
      { "export", "normal", NULL, NULL, "deluxe", NULL, NULL, NULL, NULL, NULL, NULL, "disabled" } },
   { "scud", NULL, { "export", "normal", "single", "1", "twin" } },
   { "scudau", "scud", { NULL, "normal", "single", "1", "twin" } },
   { "scuddx", "scud", { "export", "normal" } },
   { "scuddxo", "scud", { "export", "normal" } },
   { "scudplus", "scud", { "export", "normal", "single", "1", "twin" } },
   { "scudplusa", "scud", { "export", "normal", "single", "1", "twin" } },
   { "skichamp", NULL, { "export", NULL, "stand_alone", "1" } },
   { "spikeofe", NULL, { "export", "normal", "single" } },
   { "spikeout", NULL, { "export", "normal", "single" } },
   { "srally2", NULL,
      { "export", "normal", "stand_alone", NULL, "deluxe", NULL, NULL, NULL, NULL, NULL, "driver" } },
   { "srally2dx", "srally2",
      { "export", "normal", NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, "driver" } },
   { "swtrilgy", NULL,
      { "export", "normal", NULL, NULL, "upright", NULL, NULL, NULL, NULL, "enable", NULL, "disabled" } },
   { "swtrilgya", "swtrilgy",
      { "export", "normal", NULL, NULL, "upright", NULL, NULL, NULL, NULL, "enable", NULL, "disabled" } },
   { "vf3", NULL, { "export", "normal" } },
   { "vf3a", "vf3", { "export", "normal" } },
   { "vf3c", "vf3", { "export", "normal" } },
   { "vf3tb", "vf3", { "export", "normal" } },
   { "von2", NULL, { "export", "level_10", "no_link", "seat_a", NULL, NULL, "crt" } },
   { "von254g", "von2", { "export", "level_10", "no_link", "seat_a", NULL, NULL, "crt" } },
   { "von2a", "von2", { "export", "level_10", "no_link", "seat_a", NULL, NULL, "crt" } },
   { "von2o", "von2", { "export", "level_10", "no_link", "seat_a", NULL, NULL, "crt" } },
   { "vs2", NULL, { "export", "normal" } },
   { "vs215", "vs2", { "export", "normal" } },
   { "vs215o", "vs2", { NULL, "normal" } },
   { "vs298", NULL, { "export", "normal" } },
   { "vs29815", "vs298", { NULL, "normal" } },
   { "vs2v991", NULL, { "export", "normal" } },
   { "vs299a", "vs2v991", { "export", "normal" } },
   { "vs299", "vs2v991", { "export", "normal" } },
   { "vs299j", "vs2v991", { NULL, "normal" } },
   { "vs29915", "vs2v991", { "export", "normal" } },
   { "vs29915a", "vs2v991", { "export", "normal" } },
   { "vs29915j", "vs2v991", { NULL, "normal" } },
};

const unsigned nvram_game_count = ARRAY_SIZE(nvram_games);

/******************************************************************************
 What the settings can be
******************************************************************************/

static const nvram_value_t country_juea0[] =
{
   { "japan", "Japan", 0 }, { "usa", "USA", 1 }, { "export", "Export", 2 },
   { "australia", "Australia", 3 }
};
static const nvram_value_t country_juea1[] =
{
   { "japan", "Japan", 1 }, { "usa", "USA", 2 }, { "export", "Export", 3 },
   { "australia", "Australia", 4 }
};
static const nvram_value_t country_jueak1[] =
{
   { "japan", "Japan", 1 }, { "usa", "USA", 2 }, { "export", "Export", 3 },
   { "australia", "Australia", 4 }, { "korea", "Korea", 5 }
};
static const nvram_value_t country_jueka0[] =
{
   { "japan", "Japan", 0 }, { "usa", "USA", 1 }, { "export", "Export", 2 }, { "korea", "Korea", 3 },
   { "australia", "Australia", 4 }
};
static const nvram_value_t country_jue0[] =
{
   { "japan", "Japan", 0 }, { "usa", "USA", 1 }, { "export", "Export", 2 }
};
static const nvram_value_t country_uea1[] =
{
   { "usa", "USA", 1 }, { "export", "Export", 2 }, { "australia", "Australia", 3 }
};
static const nvram_value_t country_eu0[] =
{
   { "export", "Export", 0 }, { "usa", "USA", 1 }
};
static const nvram_value_t country_juae0[] =
{
   { "japan", "Japan", 0 }, { "usa", "USA", 1 }, { "australia", "Australia", 2 },
   { "export", "Export", 3 }
};
static const nvram_value_t country_ue1[] =
{
   { "usa", "USA", 1 }, { "export", "Export", 2 }
};
static const nvram_value_t country_jue_asia0[] =
{
   { "japan", "Japan", 0 }, { "usa", "USA", 1 }, { "export", "Export", 2 }, { "asia", "Asia", 3 }
};
static const nvram_value_t country_rally[] =
{
   { "japan", "Japan", 0x8000 }, { "usa", "USA", 0x9000 }, { "australia", "Australia", 0xa000 },
   { "export", "Export", 0xc000 }
};
static const nvram_value_t country_star_wars[] =
{
   { "japan", "Japan", 0x8000 }, { "usa", "USA", 0x9000 }, { "australia", "Australia", 0xa000 },
   { "korea", "Korea", 0xb000 }, { "export", "Export", 0xc000 }
};
static const nvram_value_t difficulty_bass[] =
{
   { "very_easy", "Very Easy", 0 }, { "medium_easy", "Medium Easy", 1 }, { "normal", "Normal", 2 },
   { "medium_hard", "Medium Hard", 3 }, { "very_hard", "Very Hard", 4 }
};
static const nvram_value_t difficulty_easy_harder[] =
{
   { "easy", "Easy", 0 }, { "normal", "Normal", 1 }, { "hard", "Hard", 2 },
   { "harder", "Harder", 3 }
};
static const nvram_value_t difficulty_very_easy[] =
{
   { "very_easy", "Very Easy", 0 }, { "easy", "Easy", 1 }, { "normal", "Normal", 2 },
   { "hard", "Hard", 3 }, { "very_hard", "Very Hard", 4 }
};
static const nvram_value_t difficulty_easy_hardest[] =
{
   { "easy", "Easy", 0 }, { "normal", "Normal", 1 }, { "hard", "Hard", 2 },
   { "hardest", "Hardest", 3 }
};
static const nvram_value_t difficulty_easiest[] =
{
   { "easiest", "Easiest", 0 }, { "easy", "Easy", 1 }, { "normal", "Normal", 2 },
   { "hard", "Hard", 3 }, { "hardest", "Hardest", 4 }
};
static const nvram_value_t difficulty_harley[] =
{
   { "normal", "Normal", 0x00 }, { "plus_05", "+5 Seconds", 0x05 },
   { "plus_10", "+10 Seconds", 0x0a }, { "plus_15", "+15 Seconds", 0x0f },
   { "plus_20", "+20 Seconds", 0x14 }, { "minus_10", "-10 Seconds", 0xf6 },
   { "minus_05", "-5 Seconds", 0xfb }
};
static const nvram_value_t difficulty_rally[] =
{
   { "normal", "Normal", 0x00 }, { "hard", "Hard", 0x08 }, { "very_hard", "Very Hard", 0x10 },
   { "very_easy", "Very Easy", 0x18 }, { "easy", "Easy", 0x20 }
};
static const nvram_value_t difficulty_star_wars[] =
{
   { "very_easy", "Very Easy", 0x00 }, { "easy", "Easy", 0x08 }, { "normal", "Normal", 0x10 },
   { "hard", "Hard", 0x18 }, { "very_hard", "Very Hard", 0x20 }
};
static const nvram_value_t difficulty8[] =
{
   { "level_1", "Level 1", 0x00 }, { "level_2", "Level 2", 0x20 }, { "level_3", "Level 3", 0x40 },
   { "level_4", "Level 4", 0x60 }, { "level_5", "Level 5", 0x80 }, { "level_6", "Level 6", 0xa0 },
   { "level_7", "Level 7", 0xc0 }, { "level_8", "Level 8", 0xe0 }
};
static const nvram_value_t difficulty16[] =
{
   { "level_1", "Level 1", 0x00 }, { "level_2", "Level 2", 0x10 }, { "level_3", "Level 3", 0x20 },
   { "level_4", "Level 4", 0x30 }, { "level_5", "Level 5", 0x40 }, { "level_6", "Level 6", 0x50 },
   { "level_7", "Level 7", 0x60 }, { "level_8", "Level 8", 0x70 }, { "level_9", "Level 9", 0x80 },
   { "level_10", "Level 10", 0x90 }, { "level_11", "Level 11", 0xa0 },
   { "level_12", "Level 12", 0xb0 }, { "level_13", "Level 13", 0xc0 },
   { "level_14", "Level 14", 0xd0 }, { "level_15", "Level 15", 0xe0 },
   { "level_16", "Level 16", 0xf0 }
};
static const nvram_value_t cabinet_twin_special[] =
{
   { "twin", "Twin", 0 }, { "special", "Special", 1 }
};
static const nvram_value_t link_daytona[] =
{
   { "single", "Single", 0 }, { "master", "Master", 1 }, { "slave", "Slave", 2 },
   { "live", "Live", 3 }
};
static const nvram_value_t link_single[] =
{
   { "single", "Single", 0 }, { "master", "Master", 1 }, { "slave", "Slave", 2 }
};
static const nvram_value_t link_a3_four[] =
{
   { "master", "Master", 0 }, { "slave", "Slave", 1 }, { "satellite", "Satellite", 2 },
   { "no_link", "No Link", 3 }
};
static const nvram_value_t link_le_mans[] =
{
   { "master", "Master", 0 }, { "slave", "Slave", 1 }, { "no_link", "No Link", 2 }
};
static const nvram_value_t link_stand_alone[] =
{
   { "stand_alone", "Stand Alone", 0 }, { "master", "Master", 1 }, { "slave", "Slave", 2 }
};
static const nvram_value_t link_rally[] =
{
   { "stand_alone", "Stand Alone", 0x000 }, { "master_car_1", "Master, Car 1", 0x040 },
   { "slave_car_2", "Slave, Car 2", 0x080 }, { "slave_car_3", "Slave, Car 3", 0x0c0 },
   { "slave_car_4", "Slave, Car 4", 0x100 }, { "relay", "Relay", 0x140 }
};
static const nvram_value_t car16[] =
{
   { "1", "Car 1", 0 }, { "2", "Car 2", 1 }, { "3", "Car 3", 2 }, { "4", "Car 4", 3 },
   { "5", "Car 5", 4 }, { "6", "Car 6", 5 }, { "7", "Car 7", 6 }, { "8", "Car 8", 7 },
   { "9", "Car 9", 8 }, { "10", "Car 10", 9 }, { "11", "Car 11", 10 }, { "12", "Car 12", 11 },
   { "13", "Car 13", 12 }, { "14", "Car 14", 13 }, { "15", "Car 15", 14 }, { "16", "Car 16", 15 }
};
static const nvram_value_t car8[] =
{
   { "1", "Car 1", 0 }, { "2", "Car 2", 1 }, { "3", "Car 3", 2 }, { "4", "Car 4", 3 },
   { "5", "Car 5", 4 }, { "6", "Car 6", 5 }, { "7", "Car 7", 6 }, { "8", "Car 8", 7 }
};
static const nvram_value_t machine4[] =
{
   { "1", "Machine 1", 0 }, { "2", "Machine 2", 1 }, { "3", "Machine 3", 2 },
   { "4", "Machine 4", 3 }
};
static const nvram_value_t cabinet4[] =
{
   { "1", "Cabinet 1", 0 }, { "2", "Cabinet 2", 1 }, { "3", "Cabinet 3", 2 },
   { "4", "Cabinet 4", 3 }
};
static const nvram_value_t le_mans_link_id[] =
{
   { "1", "Cabinet 1", 0 }, { "2", "Cabinet 2", 1 }, { "3", "Cabinet 3", 2 },
   { "4", "Cabinet 4", 3 }, { "satellite", "Satellite", 4 }
};
static const nvram_value_t von_seats[] =
{
   { "seat_a", "Seat A (Good)", 0 }, { "seat_b", "Seat B (Evil)", 1 },
   { "seat_c", "Seat C (Good)", 2 }, { "seat_d", "Seat D (Evil)", 3 }
};
static const nvram_value_t cabinet_deluxe_twin[] =
{
   { "deluxe", "Deluxe", 0 }, { "twin", "Twin", 1 }
};
static const nvram_value_t cabinet_standard_deluxe[] =
{
   { "standard", "Standard", 0 }, { "deluxe", "Deluxe", 1 }
};
static const nvram_value_t cabinet_deluxe_standard[] =
{
   { "deluxe", "Deluxe", 0 }, { "standard", "Standard", 1 }
};
static const nvram_value_t cabinet_le_mans[] =
{
   { "twin_lemans", "Twin Le Mans", 0 }, { "twin_normal", "Twin Normal", 1 }
};
static const nvram_value_t cabinet_rally[] =
{
   { "twin", "Twin", 0 }, { "deluxe", "Deluxe", 0x400 }
};
static const nvram_value_t cabinet_star_wars[] =
{
   { "upright", "Upright", 0 }, { "deluxe", "Deluxe", 0x400 }
};
static const nvram_value_t special_car[] =
{
   { "mclaren", "McLaren", 0 }, { "skyline", "Skyline", 1 }, { "ferrari", "Ferrari", 2 },
   { "porsche", "Porsche", 3 }, { "mazda", "Mazda", 4 }, { "sauber", "Sauber", 5 },
   { "none", "None", 6 }
};
static const nvram_value_t display_type[] =
{
   { "crt", "CRT", 0 }, { "projector", "Projector", 1 }
};
static const nvram_value_t off_on[] =
{
   { "off", "Off", 0 }, { "on", "On", 1 }
};
static const nvram_value_t vocal[] =
{
   { "dennis", "Dennis", 0 }, { "mitsuyoshi", "Mitsuyoshi", 1 }
};
static const nvram_value_t lever_feedback[] =
{
   { "enable", "ON", 1 }, { "disable", "Disable", 0 }
};
static const nvram_value_t default_view[] =
{
   { "driver", "Driver", 0 }, { "behind", "Behind", 0x0004 }
};
static const nvram_value_t provide_calibration_data[] =
{
   { "disabled", "OFF", 0 }, { "enabled", "ON", 1 }
};

#define VALUES(values) values, ARRAY_SIZE(values)

#define LINK_DESCRIPTION \
   "Set the native link mode stored in NVRAM. Native roles are independent of " \
   "RetroArch host/client identity and Linked Cabinets. Auto Network Role " \
   "Settings takes priority while enabled."

static const nvram_setting_info_t country_juea0_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_juea0)
};
static const nvram_setting_info_t country_juea1_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_juea1)
};
static const nvram_setting_info_t country_jueak1_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_jueak1)
};
static const nvram_setting_info_t country_jueka0_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_jueka0)
};
static const nvram_setting_info_t country_jue0_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_jue0)
};
static const nvram_setting_info_t country_uea1_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_uea1)
};
static const nvram_setting_info_t country_eu0_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_eu0)
};
static const nvram_setting_info_t country_juae0_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_juae0)
};
static const nvram_setting_info_t country_ue1_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_ue1)
};
static const nvram_setting_info_t country_asia_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_jue_asia0)
};
static const nvram_setting_info_t country_rally_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_rally)
};
static const nvram_setting_info_t country_star_wars_info =
{
   "Country", "Set the machine country stored in NVRAM.",
   VALUES(country_star_wars)
};
static const nvram_setting_info_t difficulty_bass_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_bass)
};
static const nvram_setting_info_t difficulty_easy_harder_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_easy_harder)
};
static const nvram_setting_info_t difficulty_very_easy_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_very_easy)
};
static const nvram_setting_info_t difficulty_easy_hardest_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_easy_hardest)
};
static const nvram_setting_info_t difficulty_easiest_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_easiest)
};
static const nvram_setting_info_t difficulty_harley_info =
{
   "Difficulty", "Set Harley-Davidson's time adjustment stored in NVRAM.",
   VALUES(difficulty_harley)
};
static const nvram_setting_info_t difficulty_rally_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_rally)
};
static const nvram_setting_info_t difficulty_star_wars_info =
{
   "Difficulty", "Set the operator difficulty stored in NVRAM.",
   VALUES(difficulty_star_wars)
};
static const nvram_setting_info_t difficulty8_info =
{
   "Difficulty", "Set the operator difficulty level stored in NVRAM.",
   VALUES(difficulty8)
};
static const nvram_setting_info_t difficulty16_info =
{
   "Difficulty", "Set the operator difficulty level stored in NVRAM.",
   VALUES(difficulty16)
};
static const nvram_setting_info_t cabinet_twin_special_info =
{
   "Cabinet Type", "Select Daytona USA 2 Power Edition's cabinet type stored in NVRAM.",
   VALUES(cabinet_twin_special)
};
static const nvram_setting_info_t link_daytona_info =
{
   "Link Mode", LINK_DESCRIPTION,
   VALUES(link_daytona)
};
static const nvram_setting_info_t link_single_info =
{
   "Link Mode", LINK_DESCRIPTION,
   VALUES(link_single)
};
static const nvram_setting_info_t link_a3_info =
{
   "Link Mode", LINK_DESCRIPTION,
   VALUES(link_a3_four)
};
static const nvram_setting_info_t link_le_mans_info =
{
   "Link Mode", LINK_DESCRIPTION,
   VALUES(link_le_mans)
};
static const nvram_setting_info_t link_stand_alone_info =
{
   "Link Mode", LINK_DESCRIPTION,
   VALUES(link_stand_alone)
};
static const nvram_setting_info_t link_rally_info =
{
   "Link Configuration", LINK_DESCRIPTION,
   VALUES(link_rally)
};
static const nvram_setting_info_t car16_info =
{
   "Car Number", "Set the linked-cabinet car number stored in NVRAM.",
   VALUES(car16)
};
static const nvram_setting_info_t car8_info =
{
   "Car Number", "Set the linked-cabinet car number stored in NVRAM.",
   VALUES(car8)
};
static const nvram_setting_info_t machine4_info =
{
   "Machine Number", "Set the linked machine number stored in NVRAM.",
   VALUES(machine4)
};
static const nvram_setting_info_t cabinet4_info =
{
   "Cabinet Number", "Set the linked cabinet number stored in NVRAM.",
   VALUES(cabinet4)
};
static const nvram_setting_info_t le_mans_link_id_info =
{
   "Cabinet Number", "Set the linked cabinet or satellite identity stored in NVRAM.",
   VALUES(le_mans_link_id)
};
static const nvram_setting_info_t von_seat_info =
{
   "Seat", "Set the linked Virtual On seat stored in NVRAM.",
   VALUES(von_seats)
};
static const nvram_setting_info_t cabinet_deluxe_twin_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_deluxe_twin)
};
static const nvram_setting_info_t cabinet_standard_deluxe_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_standard_deluxe)
};
static const nvram_setting_info_t cabinet_deluxe_standard_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_deluxe_standard)
};
static const nvram_setting_info_t cabinet_le_mans_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_le_mans)
};
static const nvram_setting_info_t cabinet_rally_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_rally)
};
static const nvram_setting_info_t cabinet_star_wars_info =
{
   "Cabinet Type", "Set the cabinet type stored in NVRAM.",
   VALUES(cabinet_star_wars)
};
static const nvram_setting_info_t special_car_info =
{
   "Special Car", "Set the special car selection stored in NVRAM.",
   VALUES(special_car)
};
static const nvram_setting_info_t display_type_info =
{
   "Display Type", "Set the cabinet display type stored in NVRAM.",
   VALUES(display_type)
};
static const nvram_setting_info_t christmas_info =
{
   "Christmas Mode", "Set Magical Truck Adventure's Christmas mode stored in NVRAM.",
   VALUES(off_on)
};
static const nvram_setting_info_t vocal_info =
{
   "Vocal", "Select the Daytona USA 2 vocal version stored in NVRAM.",
   VALUES(vocal)
};
static const nvram_setting_info_t lever_feedback_info =
{
   "Lever Feedback", "Enable or disable Star Wars Trilogy Arcade's Deluxe cabinet lever feedback stored in NVRAM.",
   VALUES(lever_feedback)
};
static const nvram_setting_info_t default_view_info =
{
   "Default View", "Select Sega Rally 2's default driving view stored in NVRAM.",
   VALUES(default_view)
};
static const nvram_setting_info_t provide_calibration_data_info =
{
   "Provide Calibration Data", "Apply validated title-specific calibration data at startup, overwriting calibration stored by the Service Menu.",
   VALUES(provide_calibration_data)
};

static const nvram_setting_info_t *const family_settings[FAMILIES][NVRAM_SETTINGS] =
{
   /* Bass */
   { &country_juea0_info, &difficulty_bass_info },
   /* Daytona2 */
   {
      &country_jueak1_info, &difficulty_easy_harder_info, &link_daytona_info, &car16_info,
      &cabinet_deluxe_twin_info, NULL, NULL, NULL, &vocal_info
   },
   /* DirtDevils */
   { &country_juea0_info, &difficulty16_info, &link_a3_info, &machine4_info },
   /* Eca */
   { NULL, &difficulty_very_easy_info },
   /* FightingVipers2 */
   { &country_asia_info, &difficulty_very_easy_info },
   /* Harley */
   {
      &country_jueka0_info, &difficulty_harley_info, &link_stand_alone_info, &cabinet4_info,
      &cabinet_deluxe_standard_info
   },
   /* Lamachin */
   {
      &country_juea1_info, &difficulty8_info, NULL, NULL, &cabinet_standard_deluxe_info, NULL, NULL,
      NULL, NULL, NULL, NULL, &provide_calibration_data_info
   },
   /* LeMans24 */
   {
      &country_juea0_info, &difficulty16_info, &link_le_mans_info, &le_mans_link_id_info,
      &cabinet_le_mans_info, &special_car_info
   },
   /* LostWorld */
   {
      &country_juea0_info, &difficulty16_info, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL,
      &provide_calibration_data_info
   },
   /* MagTruck */
   { &country_uea1_info, &difficulty16_info, NULL, NULL, NULL, NULL, NULL, &christmas_info },
   /* OceanHunter */
   {
      &country_jueak1_info, &difficulty_easy_hardest_info, NULL, NULL,
      &cabinet_deluxe_standard_info, NULL, NULL, NULL, NULL, NULL, NULL,
      &provide_calibration_data_info
   },
   /* Scud */
   {
      &country_jue0_info, &difficulty_easy_hardest_info, &link_single_info, &car8_info,
      &cabinet_deluxe_twin_info
   },
   /* SkiChamp */
   { &country_jueka0_info, NULL, &link_stand_alone_info, &cabinet4_info },
   /* Spikeout */
   { &country_juea1_info, &difficulty_easiest_info, &link_single_info },
   /* SegaRally2 */
   {
      &country_rally_info, &difficulty_rally_info, &link_rally_info, NULL, &cabinet_rally_info,
      NULL, NULL, NULL, NULL, NULL, &default_view_info
   },
   /* StarWars */
   {
      &country_star_wars_info, &difficulty_star_wars_info, NULL, NULL, &cabinet_star_wars_info,
      NULL, NULL, NULL, NULL, &lever_feedback_info, NULL, &provide_calibration_data_info
   },
   /* VirtuaFighter3 */
   { &country_asia_info, &difficulty_easy_hardest_info },
   /* VirtualOn2 */
   {
      &country_juea0_info, &difficulty16_info, &link_a3_info, &von_seat_info, NULL, NULL,
      &display_type_info
   },
   /* Vs2 */
   { &country_eu0_info, &difficulty_easy_hardest_info },
   /* Vs298 */
   { &country_juae0_info, &difficulty_easy_hardest_info },
   /* Vs299 */
   { &country_ue1_info, &difficulty_easy_hardest_info },
};

const char *nvram_setting_suffix(enum nvram_setting setting)
{
   static const char *const suffixes[NVRAM_SETTINGS] =
   {
      "country", "difficulty", "link_mode", "car_number", "cabinet", "special_car", "display_type",
      "christmas_mode", "vocal", "lever_feedback", "default_view", "provide_calibration_data"
   };
   return suffixes[setting];
}

static enum nvram_family find_family(const game_t *game)
{
   static const struct { const char *name; enum nvram_family family; } families[] =
   {
      { "bassdx",   FAMILY_BASS },
      { "daytona2", FAMILY_DAYTONA2 },
      { "dirtdvls", FAMILY_DIRT_DEVILS },
      { "eca",      FAMILY_ECA },
      { "fvipers2", FAMILY_FIGHTING_VIPERS2 },
      { "harley",   FAMILY_HARLEY },
      { "lamachin", FAMILY_LAMACHIN },
      { "lemans24", FAMILY_LE_MANS24 },
      { "lostwsga", FAMILY_LOST_WORLD },
      { "magtruck", FAMILY_MAG_TRUCK },
      { "oceanhun", FAMILY_OCEAN_HUNTER },
      { "scud",     FAMILY_SCUD },
      { "skichamp", FAMILY_SKI_CHAMP },
      { "spikeout", FAMILY_SPIKEOUT },
      { "spikeofe", FAMILY_SPIKEOUT },
      { "srally2",  FAMILY_SEGA_RALLY2 },
      { "swtrilgy", FAMILY_STAR_WARS },
      { "vf3",      FAMILY_VIRTUA_FIGHTER3 },
      { "von2",     FAMILY_VIRTUAL_ON2 },
      { "vs2",      FAMILY_VS2 },
      { "vs298",    FAMILY_VS298 },
      { "vs2v991",  FAMILY_VS299 }
   };
   /* Prototypes, location tests and a bad dump, whose NVRAM is not that of the rest */
   static const char *const others[] = { "mgtrkbad", "srally2p", "srally2pa", "lostwsgp", "swtrilgyp", "ecap" };
   const char *name = *game->parent ? game->parent : game->name;
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(others); i++)
      if (!strcmp(game->name, others[i]))
         return FAMILY_NONE;
   for (i = 0; i < ARRAY_SIZE(families); i++)
      if (!strcmp(name, families[i].name))
         return families[i].family;
   return FAMILY_NONE;
}

/* Settings that a variant does not have although its family does */
static bool is_missing(const char *name, enum nvram_setting setting)
{
   switch (setting)
   {
      case NVRAM_COUNTRY:
         return !strcmp(name, "vs215o") || !strcmp(name, "vs29815") || !strcmp(name, "vs299j")
             || !strcmp(name, "vs29915j") || !strcmp(name, "scudau");
      case NVRAM_LINK_MODE:
      case NVRAM_CABINET:
         return !strcmp(name, "scuddx") || !strcmp(name, "scuddxo") || !strcmp(name, "srally2dx");
      case NVRAM_LINK_ID:
         return !strcmp(name, "scuddx") || !strcmp(name, "scuddxo");
      default:
         return false;
   }
}

const nvram_setting_info_t *nvram_setting_find(const game_t *game, enum nvram_setting setting)
{
   const enum nvram_family family = find_family(game);

   if (family == FAMILY_NONE || is_missing(game->name, setting))
      return NULL;
   if (setting == NVRAM_COUNTRY && !strcmp(game->name, "vf3a"))
      return &country_jue0_info;
   if (setting == NVRAM_CABINET && !strcmp(game->name, "dayto2pe"))
      return &cabinet_twin_special_info;
   return family_settings[family][setting];
}

const char *nvram_setting_default(const game_t *game, enum nvram_setting setting)
{
   unsigned i;

   for (i = 0; i < nvram_game_count; i++)
      if (!strcmp(game->name, nvram_games[i].name))
         return nvram_games[i].defaults[setting];
   return NULL;
}

static const nvram_value_t *find_value(const game_t *game, enum nvram_setting setting, const char *key)
{
   const nvram_setting_info_t *info = key ? nvram_setting_find(game, setting) : NULL;
   unsigned i;

   if (info)
      for (i = 0; i < info->count; i++)
         if (!strcmp(key, info->values[i].key))
            return &info->values[i];
   return NULL;
}

bool nvram_setting_has(const game_t *game, enum nvram_setting setting, const char *value)
{
   return find_value(game, setting, value) != NULL;
}

/******************************************************************************
 Linked cabinets
******************************************************************************/

unsigned nvram_link_roles(const game_t *game)
{
   if (!nvram_setting_find(game, NVRAM_LINK_MODE))
      return 0;
   switch (find_family(game))
   {
      case FAMILY_SPIKEOUT:      /* only a role, no number */
         return 2;
      case FAMILY_DAYTONA2:
         return 16;
      case FAMILY_SCUD:
         return 8;
      default:
         return 4;
   }
}

bool nvram_link_has_relay(const game_t *game)
{
   if (!nvram_link_roles(game))
      return false;
   switch (find_family(game))
   {
      case FAMILY_DAYTONA2:
      case FAMILY_SEGA_RALLY2:
      case FAMILY_DIRT_DEVILS:
      case FAMILY_LE_MANS24:
      case FAMILY_VIRTUAL_ON2:
         return true;
      default:
         return false;
   }
}

bool nvram_link_select(const game_t *game, const char *role, nvram_selection_t *selection)
{
   static const char *const numbers[] =
   {
      "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"
   };
   static const char *const rally[] = { "master_car_1", "slave_car_2", "slave_car_3", "slave_car_4" };
   static const char *const seats[] = { "seat_a", "seat_b", "seat_c", "seat_d" };
   const unsigned roles           = nvram_link_roles(game);
   const enum nvram_family family = find_family(game);
   const char *id                 = nvram_setting_default(game, NVRAM_LINK_ID);
   const char *mode               = NULL;

   if (!roles)
      return false;
   if (!strcmp(role, "0"))
      mode = nvram_setting_default(game, NVRAM_LINK_MODE);
   else if (!strcmp(role, "r"))
   {
      if (!nvram_link_has_relay(game))
         return false;
      if (family == FAMILY_DAYTONA2)
         mode = "live";
      else if (family == FAMILY_SEGA_RALLY2)
         mode = "relay";
      else if (family == FAMILY_LE_MANS24)
      {
         /* Which has it as the number of the cabinet, not as its mode */
         mode = "slave";
         id   = "satellite";
      }
      else
         mode = "satellite";
   }
   else
   {
      unsigned i = 0;

      while (i < roles && strcmp(role, numbers[i]))
         i++;
      if (i == roles)
         return false;
      mode = i ? "slave" : "master";
      if (family == FAMILY_SEGA_RALLY2)
         mode = rally[i];
      else if (family == FAMILY_VIRTUAL_ON2)
         id = seats[i];
      else if (nvram_setting_find(game, NVRAM_LINK_ID))
         id = numbers[i];
   }

   if (!nvram_setting_has(game, NVRAM_LINK_MODE, mode) || (id && !nvram_setting_has(game, NVRAM_LINK_ID, id)))
      return false;
   selection->values[NVRAM_LINK_MODE] = mode;
   if (id)
      selection->values[NVRAM_LINK_ID] = id;
   return true;
}

/******************************************************************************
 The NVRAM
******************************************************************************/

/* Where a setting is: in the word of the EEPROM, or at the offset in backup RAM */
enum nvram_place
{
   PLACE_WORD = 0,   /* the bits of the mask, as the value has them */
   PLACE_HIGH,       /* the high byte */
   PLACE_LOW,
   PLACE_HIGH_COPY,  /* and also in the second copy of the settings */
   PLACE_LOW_COPY,
   PLACE_BACKUP
};

typedef struct nvram_field
{
   int      family;
   int      setting;
   int      place;
   uint32_t index;
   uint16_t mask;
} nvram_field_t;

/* Words from the first copy of the settings to the second */
#define COPY 29

/* The settings that are just stored. The rest are in nvram_apply(). */
static const nvram_field_t fields[] =
{
   { FAMILY_BASS,             NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_BASS,             NVRAM_DIFFICULTY,     PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_DAYTONA2,         NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_DAYTONA2,         NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  16, 0 },
   { FAMILY_DAYTONA2,         NVRAM_LINK_MODE,      PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_DAYTONA2,         NVRAM_LINK_ID,        PLACE_LOW_COPY,  15, 0 },
   { FAMILY_DAYTONA2,         NVRAM_VOCAL,          PLACE_LOW_COPY,  19, 0 },
   { FAMILY_DIRT_DEVILS,      NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_DIRT_DEVILS,      NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00f0 },
   { FAMILY_DIRT_DEVILS,      NVRAM_LINK_MODE,      PLACE_LOW,       12, 0 },
   { FAMILY_DIRT_DEVILS,      NVRAM_LINK_ID,        PLACE_HIGH,      23, 0 },
   { FAMILY_ECA,              NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  20, 0 },
   { FAMILY_FIGHTING_VIPERS2, NVRAM_DIFFICULTY,     PLACE_BACKUP,    94, 0 },
   { FAMILY_FIGHTING_VIPERS2, NVRAM_COUNTRY,        PLACE_BACKUP,    111, 0 },
   { FAMILY_HARLEY,           NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_HARLEY,           NVRAM_DIFFICULTY,     PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_HARLEY,           NVRAM_LINK_ID,        PLACE_LOW_COPY,  17, 0 },
   { FAMILY_HARLEY,           NVRAM_CABINET,        PLACE_HIGH_COPY, 16, 0 },
   { FAMILY_LAMACHIN,         NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_LAMACHIN,         NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00e0 },
   { FAMILY_LAMACHIN,         NVRAM_CABINET,        PLACE_HIGH,      14, 0 },
   { FAMILY_LE_MANS24,        NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_LE_MANS24,        NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00f0 },
   { FAMILY_LE_MANS24,        NVRAM_LINK_MODE,      PLACE_LOW,       12, 0 },
   { FAMILY_LE_MANS24,        NVRAM_LINK_ID,        PLACE_LOW,       25, 0 },
   { FAMILY_LE_MANS24,        NVRAM_CABINET,        PLACE_HIGH,      14, 0 },
   { FAMILY_LE_MANS24,        NVRAM_SPECIAL_CAR,    PLACE_LOW,       22, 0 },
   { FAMILY_LOST_WORLD,       NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_LOST_WORLD,       NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00f0 },
   { FAMILY_MAG_TRUCK,        NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_MAG_TRUCK,        NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00f0 },
   { FAMILY_MAG_TRUCK,        NVRAM_CHRISTMAS_MODE, PLACE_LOW,       17, 0 },
   { FAMILY_OCEAN_HUNTER,     NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_OCEAN_HUNTER,     NVRAM_DIFFICULTY,     PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_OCEAN_HUNTER,     NVRAM_CABINET,        PLACE_HIGH_COPY, 16, 0 },
   { FAMILY_SCUD,             NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_SCUD,             NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  16, 0 },
   { FAMILY_SCUD,             NVRAM_LINK_MODE,      PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_SCUD,             NVRAM_LINK_ID,        PLACE_LOW_COPY,  15, 0 },
   { FAMILY_SCUD,             NVRAM_CABINET,        PLACE_HIGH_COPY, 16, 0 },
   { FAMILY_SKI_CHAMP,        NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_SKI_CHAMP,        NVRAM_LINK_ID,        PLACE_LOW_COPY,  19, 0 },
   { FAMILY_SPIKEOUT,         NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_SPIKEOUT,         NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  16, 0 },
   { FAMILY_SPIKEOUT,         NVRAM_LINK_MODE,      PLACE_HIGH_COPY, 15, 0 },
   { FAMILY_SEGA_RALLY2,      NVRAM_COUNTRY,        PLACE_WORD,      12, 0xf000 },
   { FAMILY_SEGA_RALLY2,      NVRAM_DIFFICULTY,     PLACE_WORD,      12, 0x0038 },
   { FAMILY_SEGA_RALLY2,      NVRAM_LINK_MODE,      PLACE_WORD,      12, 0x01c0 },
   { FAMILY_SEGA_RALLY2,      NVRAM_CABINET,        PLACE_WORD,      12, 0x0400 },
   { FAMILY_SEGA_RALLY2,      NVRAM_DEFAULT_VIEW,   PLACE_WORD,      12, 0x0004 },
   { FAMILY_STAR_WARS,        NVRAM_COUNTRY,        PLACE_WORD,      12, 0xf000 },
   { FAMILY_STAR_WARS,        NVRAM_DIFFICULTY,     PLACE_WORD,      12, 0x0038 },
   { FAMILY_STAR_WARS,        NVRAM_CABINET,        PLACE_WORD,      12, 0x0400 },
   { FAMILY_STAR_WARS,        NVRAM_LEVER_FEEDBACK, PLACE_WORD,      13, 0x0001 },
   { FAMILY_VIRTUA_FIGHTER3,  NVRAM_DIFFICULTY,     PLACE_BACKUP,    122886, 0 },
   { FAMILY_VIRTUA_FIGHTER3,  NVRAM_COUNTRY,        PLACE_BACKUP,    122910, 0 },
   { FAMILY_VIRTUAL_ON2,      NVRAM_COUNTRY,        PLACE_HIGH,      12, 0 },
   { FAMILY_VIRTUAL_ON2,      NVRAM_DIFFICULTY,     PLACE_WORD,      15, 0x00f0 },
   { FAMILY_VIRTUAL_ON2,      NVRAM_LINK_MODE,      PLACE_LOW,       12, 0 },
   { FAMILY_VIRTUAL_ON2,      NVRAM_LINK_ID,        PLACE_HIGH,      25, 0 },
   { FAMILY_VIRTUAL_ON2,      NVRAM_DISPLAY_TYPE,   PLACE_HIGH,      24, 0 },
   { FAMILY_VS2,              NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_VS2,              NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  15, 0 },
   { FAMILY_VS298,            NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_VS298,            NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  15, 0 },
   { FAMILY_VS299,            NVRAM_COUNTRY,        PLACE_HIGH_COPY, 12, 0 },
   { FAMILY_VS299,            NVRAM_DIFFICULTY,     PLACE_LOW_COPY,  15, 0 }
};

/* Where the analog controls' ranges are, as they are after a calibration */
typedef struct nvram_calibration
{
   int      family;
   int      first;
   int      count;
   bool     copy;
   uint16_t words[6];
} nvram_calibration_t;

static const nvram_calibration_t calibrations[] =
{
   /* The ends of both players' X and Y */
   { FAMILY_LAMACHIN,     19, 4, true,  { 0xff00, 0xff00, 0xff00, 0xff00 } },
   /* For each player the centres of X and Y, and the ends of each */
   { FAMILY_LOST_WORLD,   23, 6, false, { 0x8080, 0xf40b, 0xf40b, 0x8080, 0xf40b, 0xf40b } },
   /* An end, the centre and the other end of X and Y. There is a third axis that is not used. */
   { FAMILY_OCEAN_HUNTER, 19, 3, true,  { 0x80ff, 0x0080, 0xff00 } },
   { FAMILY_OCEAN_HUNTER, 24, 3, true,  { 0xff00, 0x80ff, 0x0080 } },
   /* The lowest, the highest and the centre of X and Y */
   { FAMILY_STAR_WARS,    24, 3, false, { 0x00ff, 0x8000, 0xff80 } }
};

static bool set_word(uint16_t *word, uint16_t mask, uint16_t value)
{
   const uint16_t old = *word;

   *word = (uint16_t)((old & ~mask) | (value & mask));
   return *word != old;
}

static bool set_byte(uint8_t *byte, uint16_t value)
{
   const uint8_t old = *byte;

   *byte = (uint8_t)value;
   return *byte != old;
}

static bool set_both(uint16_t *word, uint16_t mask, uint16_t value)
{
   const bool changed = set_word(word, mask, value);
   return set_word(word + COPY, mask, value) || changed;
}

static bool set_field(const nvram_field_t *field, uint16_t *eeprom, uint8_t *backup_ram, uint16_t value)
{
   uint16_t *word = field->place == PLACE_BACKUP ? NULL : &eeprom[field->index];

   switch (field->place)
   {
      case PLACE_HIGH:
         return set_word(word, 0xff00, (uint16_t)(value << 8));
      case PLACE_LOW:
         return set_word(word, 0x00ff, value);
      case PLACE_HIGH_COPY:
         return set_both(word, 0xff00, (uint16_t)(value << 8));
      case PLACE_LOW_COPY:
         return set_both(word, 0x00ff, value);
      case PLACE_BACKUP:
         return set_byte(&backup_ram[field->index], value);
      default:
         return set_word(word, field->mask, value);
   }
}

/* What a setting also changes besides what is in the table */
static bool set_others(const game_t *game, enum nvram_family family, enum nvram_setting setting,
      uint16_t *eeprom, uint8_t *backup_ram, uint16_t value)
{
   bool changed = false;

   if (setting == NVRAM_COUNTRY)
   {
      if (family == FAMILY_HARLEY)
      {
         changed |= set_both(&eeprom[9],  0xffff, value ? 0x0101 : 0x0102);
         changed |= set_both(&eeprom[10], 0xffff, value ? 0x0202 : 0x0101);
      }
      else if (family == FAMILY_OCEAN_HUNTER)
         changed |= set_both(&eeprom[10], 0xffff, value == 1 ? 0x0101 : 0x0202);
      else if (family == FAMILY_SEGA_RALLY2 || family == FAMILY_STAR_WARS)
         changed |= set_word(&eeprom[10], 0xffff, value == 0x9000 ? 0x6301 : 0x2701);
   }
   else if (setting == NVRAM_LINK_MODE && (family == FAMILY_HARLEY || family == FAMILY_SKI_CHAMP))
   {
      /* Whether it is linked, and then whether it is a slave */
      uint16_t *word = &eeprom[family == FAMILY_HARLEY ? 16 : 18];

      changed |= set_both(word,     0x00ff, value != 0);
      changed |= set_both(word + 1, 0xff00, value == 2 ? 0x0100 : 0);
   }
   else if (setting == NVRAM_CABINET && family == FAMILY_DAYTONA2)
   {
      if (strcmp(game->name, "dayto2pe"))
         changed |= set_both(&eeprom[16], 0xff00, (uint16_t)(value << 8));
      else
      {
         changed |= set_byte(&backup_ram[8],  value);
         changed |= set_byte(&backup_ram[14], value);
      }
   }
   else if (setting == NVRAM_CABINET && family == FAMILY_SEGA_RALLY2)
      changed |= set_word(&eeprom[13], 0x0410, value ? 0x0410 : 0);
   return changed;
}

static uint16_t crc16_byte(uint16_t crc, unsigned byte)
{
   unsigned bit;

   crc = (uint16_t)(crc ^ (byte << 8));
   for (bit = 0; bit < 8; bit++)
      crc = (uint16_t)((crc << 1) ^ (crc & 0x8000 ? 0x1021 : 0));
   return crc;
}

static uint16_t crc16(const uint16_t *words, unsigned first, unsigned last, uint16_t crc)
{
   for (; first <= last; first++)
   {
      crc = crc16_byte(crc, words[first] >> 8);
      crc = crc16_byte(crc, words[first] & 0xff);
   }
   return crc;
}

/* The checksum of the games whose EEPROM says A3: a CRC-16 again, worked out in
 * other terms */
static uint32_t a3_step(uint32_t state)
{
   return state ^ ((uint32_t)crc16_byte(0, state >> 24) << 8);
}

static uint16_t a3_checksum(const uint16_t *words)
{
   uint32_t state = 0xdebdeb00;
   unsigned i;

   for (i = 6; i <= 34; i++)
   {
      state = (a3_step(state) | (words[i] >> 8)) << 8;
      state = (a3_step(state) | (words[i] & 0xff)) << 8;
   }
   return (uint16_t)(a3_step(state) >> 8);
}

bool nvram_selection_any(const nvram_selection_t *selection)
{
   unsigned i;

   for (i = 0; i < NVRAM_SETTINGS; i++)
      if (selection->values[i])
         return true;
   return selection->calibrate;
}

/* "M3SEGA", which nearly all of them start with */
static bool is_m3_sega(const uint16_t *eeprom)
{
   return eeprom[0] == 0x4d33 && eeprom[1] == 0x5345 && eeprom[2] == 0x4741;
}

/* "SWTA" */
bool nvram_is_star_wars(const uint16_t *eeprom)
{
   return is_m3_sega(eeprom) && eeprom[3] == 0x5357 && eeprom[4] == 0x5441;
}

enum nvram_result nvram_apply(const game_t *game, uint16_t *eeprom, uint8_t *backup_ram,
      const nvram_selection_t *selection)
{
   const enum nvram_family family = find_family(game);
   uint16_t value[NVRAM_SETTINGS];
   bool     selected[NVRAM_SETTINGS];
   bool     changed   = false;
   bool     calibrate = selection->calibrate;
   unsigned i;

   /* The kind of layout. Fighting Vipers 2 and Virtua Fighter 3 have the settings in
    * the backup RAM, without a checksum. */
   switch (family)
   {
      case FAMILY_NONE:
         return NVRAM_UNSUPPORTED;
      case FAMILY_FIGHTING_VIPERS2:
      case FAMILY_VIRTUA_FIGHTER3:
         break;
      case FAMILY_SEGA_RALLY2:   /* "SRC2" */
         if (!is_m3_sega(eeprom) || eeprom[3] != 0x5352 || eeprom[4] != 0x4332)
            return NVRAM_INVALID;
         break;
      case FAMILY_STAR_WARS:
         if (!nvram_is_star_wars(eeprom))
            return NVRAM_INVALID;
         break;
      case FAMILY_DIRT_DEVILS:
      case FAMILY_LAMACHIN:
      case FAMILY_LE_MANS24:
      case FAMILY_LOST_WORLD:
      case FAMILY_MAG_TRUCK:
      case FAMILY_VIRTUAL_ON2:
         if ((eeprom[4] & 0xff00) != 0xa300)
            return NVRAM_INVALID;
         /* fall-through */
      default:
         if (!is_m3_sega(eeprom))
            return NVRAM_INVALID;
         break;
   }

   for (i = 0; i < NVRAM_SETTINGS; i++)
   {
      const nvram_value_t *found = find_value(game, (enum nvram_setting)i, selection->values[i]);

      selected[i] = found != NULL;
      value[i]    = found ? found->stored : 0;
      if (found)
         changed |= set_others(game, family, (enum nvram_setting)i, eeprom, backup_ram, value[i]);
   }
   for (i = 0; i < ARRAY_SIZE(fields); i++)
      if (fields[i].family == (int)family && selected[fields[i].setting])
         changed |= set_field(&fields[i], eeprom, backup_ram, value[fields[i].setting]);

   if (value[NVRAM_CALIBRATION])
      calibrate = true;
   for (i = 0; calibrate && i < ARRAY_SIZE(calibrations); i++)
   {
      const nvram_calibration_t *from = &calibrations[i];
      int k;

      if (from->family != (int)family)
         continue;
      for (k = 0; k < from->count; k++)
      {
         changed |= set_word(&eeprom[from->first + k], 0xffff, from->words[k]);
         if (from->copy)
            changed |= set_word(&eeprom[from->first + k + COPY], 0xffff, from->words[k]);
      }
   }

   if (!changed)
      return NVRAM_UNCHANGED;
   switch (family)
   {
      case FAMILY_FIGHTING_VIPERS2:
      case FAMILY_VIRTUA_FIGHTER3:
         break;
      case FAMILY_SEGA_RALLY2:
      case FAMILY_STAR_WARS:
         eeprom[5] = (uint16_t)~crc16(eeprom, 8, 63, 0xffff);
         break;
      case FAMILY_DIRT_DEVILS:
      case FAMILY_LAMACHIN:
      case FAMILY_LE_MANS24:
      case FAMILY_LOST_WORLD:
      case FAMILY_MAG_TRUCK:
      case FAMILY_VIRTUAL_ON2:
         eeprom[3] = a3_checksum(eeprom);
         break;
      default:
         eeprom[3] = crc16(eeprom, 6, 34, 0);
         break;
   }
   return NVRAM_CHANGED;
}
