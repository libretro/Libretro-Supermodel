/* Regression test for the save states of the smaller devices of the machine:
 * the SCSI controller, the chips that decrypt and decompress, and the drive
 * boards. One that a state is loaded into goes on as the one it was made of.
 *
 *   make devices_test && ./devices_test
 */

#include <stdio.h>
#include <string.h>

#include "Model2/Decompressor.h"
#include "Model3/53C810.h"
#include "Model3/Crypto.h"
#include "Model3/DriveBoard/DriveBoard.h"
#include "OSD/Logger.h"

static unsigned failures;

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

enum Result ErrorLog(const char *format, ...) { (void)format; return FAIL; }
void DebugLogMessage(const char *format, ...) { (void)format; }
void InfoLog(const char *format, ...)  { (void)format; }
void ppc_set_irq_line(int state)       { (void)state; }
void ppc_memory_written(UINT32 address, UINT32 size) { (void)address; (void)size; }
UINT32 ppc_get_pc(void)                { return 0; }
UINT32 ppc_get_lr(void)                { return 0; }

static UINT8 state[0x10000], off_state[0x10000];

static void open_state(blockfile_t *file, UINT8 *data, bool write)
{
   if (write)
      blockfile_open_write(file, data, sizeof(state));
   else
      blockfile_open_read(file, data, sizeof(state));
}

/* Where the game has put the controller, and that it has stopped at an interrupt instruction */
static void test_scsi(void)
{
   static UINT32 script[2] = { 0x98000000, 0 };
   blockfile_t file;
   scsi_t scsi, other;
   bus_t bus;

   bus_init(&bus, script);
   scsi_init(&scsi, &bus, NULL, 0x100);
   scsi_init(&other, &bus, NULL, 0x100);
   scsi_pci_write(&scsi, 14, 4, 32, 0, 0xC0);
   scsi.halt = true;
   open_state(&file, state, true);
   scsi_save_state(&scsi, &file);
   CHECK(blockfile_finish(&file));
   open_state(&file, state, false);
   scsi_load_state(&other, &file);
   CHECK(!file.error && other.halt && other.base_address == 0xC0);
}

static UINT16 read_word(void *object, UINT32 address)
{
   UINT32 word = address * 2654435761u + *(const UINT32 *)object;
   word ^= word >> 15;
   return (UINT16)(word * 40503u >> 7);
}

/* At any place of streams of both kinds */
static void test_crypto(void)
{
   static crypto_t crypto, other;
   UINT32 seed;
   unsigned compressed = 0, wrong = 0, i;

   crypto_init(&crypto, 0x29250e16, &seed, read_word);
   crypto_init(&other, 0x29250e16, &seed, read_word);
   for (seed = 1; seed < 200; seed++)
   {
      const unsigned count = seed * 7 % 400;
      blockfile_t file;

      crypto_set_address_low(&crypto, 0);
      crypto_set_address_high(&crypto, 0);
      crypto_set_subkey(&crypto, (UINT16)(seed * 77));
      for (i = 0; i < count; i++)
         crypto_decrypt(&crypto);
      /* The other one is somewhere else in another stream */
      crypto_set_subkey(&other, (UINT16)(seed * 99));
      for (i = 0; i < 131; i++)
         crypto_decrypt(&other);
      compressed += (crypto.header & 0x20000) != 0;

      open_state(&file, state, true);
      crypto_save_state(&crypto, &file);
      CHECK(blockfile_finish(&file));
      open_state(&file, state, false);
      crypto_load_state(&other, &file);
      CHECK(!file.error);
      for (i = 0; i < 1000; i++)
         if (crypto_decrypt(&crypto) != crypto_decrypt(&other))
            break;
      wrong += i < 1000;
   }
   CHECK(compressed > 20 && compressed < 180);
   CHECK(wrong == 0);
}

/* A board and what its motors do */
typedef struct cabinet
{
   drive_board_t board;
   float forces[4];
} cabinet_t;

static UINT8 position(void *object, unsigned axis)
{
   (void)object;
   (void)axis;
   return 0x80;
}

static void effect(void *object, unsigned axis, int number, float force)
{
   cabinet_t *cabinet = (cabinet_t *)object;
   if (number == DRIVE_EFFECT_STOP)
      memset(cabinet->forces, 0, sizeof(cabinet->forces));
   else if (axis == DRIVE_AXIS_X)
      cabinet->forces[number] = force;
}

static UINT8 rom[0x10000];

static void start(cabinet_t *cabinet, int type, bool force_feedback)
{
   drive_board_host_t host;

   host.object   = cabinet;
   host.position = position;
   host.effect   = effect;
   host.digit    = NULL;
   memset(cabinet, 0, sizeof(*cabinet));
   CHECK(drive_board_init(&cabinet->board, type, rom, &host));
   drive_board_configure(&cabinet->board, force_feedback, 5);
   drive_board_reset(&cabinet->board);
}

static size_t save(cabinet_t *cabinet, UINT8 *data)
{
   blockfile_t file;

   memset(data, 0, sizeof(state));
   open_state(&file, data, true);
   drive_board_save_state(&cabinet->board, &file);
   CHECK(blockfile_finish(&file));
   return file.offset;
}

static void load(cabinet_t *cabinet, UINT8 *data)
{
   blockfile_t file;

   open_state(&file, data, false);
   drive_board_load_state(&cabinet->board, &file);
   CHECK(!file.error);
}

static bool is_same(cabinet_t *a, cabinet_t *b)
{
   bool same = true;
   unsigned i;

   for (i = 0; i < 40; i++)
   {
      if (drive_board_read(&a->board) != drive_board_read(&b->board) || memcmp(a->forces, b->forces, sizeof(a->forces)))
         same = false;
      if (i == 20)
      {
         drive_board_write(&a->board, 0x7C);
         drive_board_write(&b->board, 0x7C);
      }
      drive_board_run_frame(&a->board);
      drive_board_run_frame(&b->board);
   }
   return same;
}

/* Has the wheel turn by the command, and sends that back */
static const UINT8 wheel_program[] =
{
   0x3E, 0xFE,             /* LD A,FEh */
   0xD3, 0x2E,             /* OUT (2Eh),A: torque */
   0xDB, 0x28,             /* IN A,(28h) */
   0xD3, 0x2A,             /* OUT (2Ah),A */
   0xD3, 0x29,             /* OUT (29h),A */
   0xC3, 0x04, 0x00        /* JP 0004h */
};

static void test_wheel(void)
{
   static cabinet_t cabinet, other, off;
   size_t size;
   unsigned i;

   memcpy(rom, wheel_program, sizeof(wheel_program));
   start(&cabinet, DRIVE_BOARD_TYPE_WHEEL, true);
   start(&other, DRIVE_BOARD_TYPE_WHEEL, true);
   start(&off, DRIVE_BOARD_TYPE_WHEEL, false);
   for (i = 0; i < 3; i++)
      drive_board_run_frame(&cabinet.board);

   /* Three commands wait to be seen one after the other, and the wheel turns */
   for (i = 0; i < 4; i++)
      drive_board_write(&cabinet.board, (UINT8)(0x50 + i));
   drive_board_run_frame(&cabinet.board);
   CHECK(drive_board_read(&cabinet.board) == 0x50 && cabinet.forces[DRIVE_EFFECT_CONSTANT_FORCE] != 0.0f);
   size = save(&cabinet, state);

   for (i = 0; i < 7; i++)
      drive_board_write(&other.board, (UINT8)(0x90 + i));
   drive_board_run_frame(&other.board);
   load(&other, state);
   CHECK(other.forces[DRIVE_EFFECT_CONSTANT_FORCE] == cabinet.forces[DRIVE_EFFECT_CONSTANT_FORCE]);
   CHECK(save(&other, off_state) == size && !memcmp(state, off_state, size));
   CHECK(is_same(&cabinet, &other));

   /* Without force feedback the board is off. States have the same size, and one that was off
    * has it stop until there is one again in which it was not. */
   CHECK(save(&off, off_state) == size);
   load(&off, state);
   CHECK(drive_board_read(&off.board) == 0xFF && off.forces[DRIVE_EFFECT_CONSTANT_FORCE] == 0.0f);
   load(&other, off_state);
   CHECK(drive_board_read(&other.board) == 0xFF && other.forces[DRIVE_EFFECT_CONSTANT_FORCE] == 0.0f);
   CHECK(save(&other, off_state) == size);
   load(&other, state);
   load(&cabinet, state);
   CHECK(drive_board_read(&other.board) == 0x50);
   CHECK(is_same(&cabinet, &other));

   drive_board_free(&cabinet.board);
   drive_board_free(&other.board);
   drive_board_free(&off.board);
}

/* A board that is simulated: how far it has started, its counter and its motor */
static void test_ski(void)
{
   static cabinet_t cabinet, other;
   unsigned i;

   start(&cabinet, DRIVE_BOARD_TYPE_SKI, true);
   start(&other, DRIVE_BOARD_TYPE_SKI, true);
   for (i = 0; i < 12; i++)
      drive_board_run_frame(&cabinet.board);
   save(&cabinet, state);
   load(&other, state);
   CHECK(is_same(&cabinet, &other));
   for (i = 0; i < 5; i++)
      drive_board_read(&cabinet.board);
   drive_board_write(&cabinet.board, 0x47);
   save(&cabinet, state);
   load(&other, state);
   CHECK(other.forces[DRIVE_EFFECT_VIBRATE] != 0.0f);
   CHECK(is_same(&cabinet, &other));
   drive_board_free(&cabinet.board);
   drive_board_free(&other.board);
}

/* The boards that games wait for answer without force feedback too, and only do not move */
static void test_no_forces(void)
{
   static cabinet_t cabinet;
   unsigned i;

   start(&cabinet, DRIVE_BOARD_TYPE_SKI, false);
   for (i = 0; i < 40; i++)
   {
      drive_board_read(&cabinet.board);
      drive_board_run_frame(&cabinet.board);
   }
   drive_board_write(&cabinet.board, 0xD1);
   drive_board_write(&cabinet.board, 0x47);
   CHECK(drive_board_read(&cabinet.board) == 0xCF && cabinet.forces[DRIVE_EFFECT_VIBRATE] == 0.0f);
   drive_board_free(&cabinet.board);

   memcpy(rom, wheel_program, sizeof(wheel_program));
   start(&cabinet, DRIVE_BOARD_TYPE_JOYSTICK, false);
   drive_board_write(&cabinet.board, 0x50);
   drive_board_run_frame(&cabinet.board);
   CHECK(drive_board_read(&cabinet.board) == 0x50 && cabinet.forces[DRIVE_EFFECT_CONSTANT_FORCE] == 0.0f);
   drive_board_free(&cabinet.board);
}

/* Codes of 1 to 12 bits, two of the longest ones, and what comes out of words that are not
 * encrypted text: also that there is none until the tables are complete */
static void test_decompressor(void)
{
   static UINT32 memory[64];
   static decompressor_t chip, other;
   blockfile_t file;
   UINT32 hash = 2166136261u;
   unsigned i;

   for (i = 0; i < 64; i++)
      memory[i] = i * 0x9E3779B9u;
   decompressor_reset(&chip);
   decompressor_write_table(&chip, false, 0x00);
   for (i = 1; i <= 12; i++)
   {
      decompressor_write_table(&chip, true, (UINT16)(i << 8 | (i - 1)));
      decompressor_write_table(&chip, true, (UINT16)(0x1000 - (0x2000 >> i)));
   }
   decompressor_set_source(&chip, 0, 0xFFFFFFFF);
   CHECK(decompressor_read(&chip, memory, 63) == 0);
   CHECK(decompressor_read(&chip, memory, 63) == 0xFFFF);
   decompressor_write_table(&chip, false, 0x80);
   for (i = 0; i < 128; i++)
      decompressor_write_table(&chip, true, (UINT16)(i * 0x0202 + 1));

   decompressor_set_source(&chip, 5, 0xFFFFFFFF);
   CHECK(decompressor_read(&chip, memory, 63) == 0);
   for (i = 0; i < 40; i++)
      hash = (hash ^ decompressor_read(&chip, memory, 63)) * 16777619u;
   CHECK(hash == 0x535499F9u);
   open_state(&file, state, true);
   decompressor_save_state(&chip, &file);
   CHECK(blockfile_finish(&file));
   decompressor_reset(&other);
   open_state(&file, state, false);
   decompressor_load_state(&other, &file);
   for (i = 0; i < 40; i++)
      CHECK(decompressor_read(&chip, memory, 63) == decompressor_read(&other, memory, 63));
   CHECK(!memcmp(&chip, &other, sizeof(chip)));
}

int main(void)
{
   test_scsi();
   test_crypto();
   test_decompressor();
   test_wheel();
   test_ski();
   test_no_forces();
   printf(failures ? "devices_test: %u failed\n" : "devices_test: ok\n", failures);
   return failures != 0;
}
