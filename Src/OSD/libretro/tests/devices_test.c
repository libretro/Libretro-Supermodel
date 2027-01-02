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
#include "Model2/Model2Drive.h"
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

/* A wheel of the Model 2 */
typedef struct motor_wheel
{
   model2_drive_t drive;
   UINT8 position;
   float force;
} motor_wheel_t;

static UINT8 motor_position(void *object, unsigned axis)
{
   (void)axis;
   return ((motor_wheel_t *)object)->position;
}

static void motor_effect(void *object, unsigned axis, int number, float force)
{
   (void)axis;
   ((motor_wheel_t *)object)->force = number == DRIVE_EFFECT_STOP ? 0.0f : force;
}

static void start_motor(motor_wheel_t *wheel, int type, const UINT8 *program, size_t size, bool force_feedback)
{
   drive_board_host_t host;

   memset(wheel, 0, sizeof(*wheel));
   memset(&host, 0, sizeof(host));
   memset(wheel->drive.rom, 0xFF, sizeof(wheel->drive.rom));
   memcpy(wheel->drive.rom, program, size);
   wheel->drive.rom[0x66] = 0xED;   /* RETN */
   wheel->drive.rom[0x67] = 0x45;
   wheel->position        = 0x80;
   host.object            = wheel;
   host.position          = motor_position;
   host.effect            = motor_effect;
   model2_drive_init(&wheel->drive, type, &host);
   model2_drive_reset(&wheel->drive, force_feedback, 5);
}

/* The command goes to the motor, and what the ADC has of the wheel is the reply */
static const UINT8 timed_program[] =
{
   0xDB, 0x27,             /* IN A,(27h) */
   0xD3, 0x46,             /* OUT (46h),A */
   0xD3, 0x80,             /* OUT (80h),A */
   0x01, 0x80, 0x08,       /* LD BC,0880h: 8 bits of port 80h */
   0x16, 0x00,             /* LD D,0 */
   0xED, 0x78,             /* IN A,(C) */
   0x0F,                   /* RRCA */
   0xCB, 0x12,             /* RL D */
   0x10, 0xF9,             /* DJNZ -7 */
   0x7A,                   /* LD A,D */
   0xD3, 0x23,             /* OUT (23h),A */
   0x18, 0xE9              /* JR 0000h */
};

/* Starts the CTC, then the command goes to the right motor and back */
static const UINT8 ctc_program[] =
{
   0x31, 0x00, 0x00,       /* LD SP,0 */
   0x3E, 0x25,             /* LD A,25h */
   0xD3, 0x11,             /* OUT (11h),A */
   0x3E, 0x3E,             /* LD A,3Eh */
   0xD3, 0x11,             /* OUT (11h),A */
   0xDB, 0x28,             /* IN A,(28h) */
   0xD3, 0x2A,             /* OUT (2Ah),A */
   0xD3, 0x29,             /* OUT (29h),A */
   0x18, 0xF8              /* JR 000Bh */
};

/* Without a servo board the two ports are the power to each side: the same programs as of the Model 2 */
static void test_direct_wheel(void)
{
   static cabinet_t cabinet, other;
   size_t size;
   unsigned i;

   memset(rom, 0, sizeof(rom));
   memcpy(rom, ctc_program, sizeof(ctc_program));
   start(&cabinet, DRIVE_BOARD_TYPE_DIRECT_WHEEL, true);
   start(&other, DRIVE_BOARD_TYPE_DIRECT_WHEEL, true);
   CHECK(drive_board_attached(&cabinet.board) && drive_board_force_feedback_strength(&cabinet.board) == 5);
   CHECK(cabinet.board.dip1 == 0x7F);
   drive_board_write(&cabinet.board, 0x37);
   for (i = 0; i < 3; i++)
      drive_board_run_frame(&cabinet.board);
   CHECK(cabinet.forces[DRIVE_EFFECT_CONSTANT_FORCE] == 38.0f / 127.0f && drive_board_read(&cabinet.board) == 0x37);
   CHECK(cabinet.forces[DRIVE_EFFECT_VIBRATE] == 0.0f && cabinet.forces[DRIVE_EFFECT_SELF_CENTER] == 0.0f);

   size = save(&cabinet, state);
   drive_board_set_force_feedback_strength(&other.board, 1);
   load(&other, state);
   CHECK(other.forces[DRIVE_EFFECT_CONSTANT_FORCE] == cabinet.forces[DRIVE_EFFECT_CONSTANT_FORCE]);
   CHECK(other.board.dip1 == 0x7F);
   CHECK(save(&other, off_state) == size && !memcmp(state, off_state, size));
   CHECK(is_same(&cabinet, &other));
   drive_board_free(&cabinet.board);
   drive_board_free(&other.board);
}

static void run_motor(motor_wheel_t *wheel, UINT8 command, unsigned frames)
{
   model2_drive_write(&wheel->drive, command);
   while (frames--)
      model2_drive_run_frame(&wheel->drive);
}

/* The Z80 at 4 MHz counts how often it gets around until the interrupt that stops it */
static void test_z80_cycles(void)
{
   static const struct
   {
      UINT8 code[12];
      int size, cycles;
   } programs[] =
   {
      { { 0x06, 0x03, 0x10, 0xFE }, 4, 7 + 13 + 13 + 8 },                 /* LD B,3; DJNZ to it */
      { { 0xAF, 0x28, 0x01, 0x76, 0x20, 0xFD }, 6, 4 + 12 + 7 },          /* XOR A; JR Z over HALT; JR NZ */
      { { 0xAF, 0xCC, 0x08, 0x00, 0x18, 0x05, 0, 0, 0xC0, 0xC8 }, 10, 4 + 17 + 5 + 11 + 12 },  /* CALL Z; JR; RET NZ; RET Z */
      { { 0x21, 0x00, 0x01, 0x54, 0x01, 0x04, 0x00, 0xED, 0xB0 }, 9, 10 + 4 + 10 + 3 * 21 + 16 },   /* LDIR of 4 bytes */
      { { 0x21, 0x00, 0x01, 0x54, 0x01, 0x04, 0x00, 0xED, 0xB8 }, 9, 10 + 4 + 10 + 3 * 21 + 16 }    /* and LDDR */
   };
   static motor_wheel_t wheel;
   unsigned i;

   for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
   {
      z80_t *z80 = &wheel.drive.z80;
      int cycles = 0;

      start_motor(&wheel, MODEL2_DRIVE_TIMED, programs[i].code, (size_t)programs[i].size, true);
      z80->pc    = 0;
      z80->sp    = 0xF000;
      while (z80->pc != (unsigned)programs[i].size + (i == 2 ? 1u : 0u) && cycles < 1000)
         cycles += z80_run(z80, 1);
      CHECK(cycles == programs[i].cycles);
   }
}

/* Loops that only wait are not run, but it has to be as if they were. The others are: a byte changes, a port is
 * read, a register counts, or it is only the same as the time before the last. */
static void test_z80_waits(void)
{
   static const UINT8 programs[][24] =
   {
      { 0x3A, 0x01, 0xE2, 0xFE, 0x50, 0xDA, 0x00, 0x00, 0x18, 0xFE },  /* LD A,(E201); CP 50; JP C */
      { 0x3A, 0x01, 0xE2, 0xB7, 0x28, 0xFA, 0x18, 0xFE },  /* OR A; JR Z */
      { 0x18, 0xFE },  /* JR to itself */
      { 0x21, 0x01, 0xE3, 0x34, 0x3A, 0x01, 0xE2, 0xB7, 0xCA, 0x00, 0x00, 0x18, 0xFE },  /* INC (HL) */
      { 0x13, 0x3A, 0x01, 0xE2, 0xB7, 0x28, 0xF9, 0x18, 0xFE },  /* INC DE */
      { 0xD9, 0x3A, 0x01, 0xE2, 0x23, 0xB7, 0x28, 0xF8, 0x18, 0xFE },  /* EXX; INC HL */
      { 0x78, 0xEE, 0x01, 0x47, 0x3A, 0x01, 0xE2, 0xB7, 0x28, 0xF6, 0x18, 0xFE },  /* B has two values in turn */
      { 0xDB, 0x20, 0x3A, 0x01, 0xE2, 0xB7, 0x28, 0xF8, 0x18, 0xFE }   /* IN A */
   };
   static motor_wheel_t whole, steps;
   unsigned i;
   int length;

   for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
      for (length = 1; length < 400; length += 7)
      {
         z80_t *a  = &whole.drive.z80;
         z80_t *b  = &steps.drive.z80;
         int ran   = 0;
         int count = 0;

         start_motor(&whole, MODEL2_DRIVE_TIMED, programs[i], sizeof(programs[i]), true);
         start_motor(&steps, MODEL2_DRIVE_TIMED, programs[i], sizeof(programs[i]), true);
         a->pc = b->pc = 0;
         ran   = z80_run(a, length);
         while (count < length)
            count += z80_run(b, 1);
         CHECK(ran == count && a->pc == b->pc && a->af[a->af_sel] == b->af[b->af_sel]);
         CHECK(a->af_sel == b->af_sel && a->regs_sel == b->regs_sel && !memcmp(a->regs, b->regs, sizeof(a->regs)));
         CHECK(!memcmp(whole.drive.state.ram, steps.drive.state.ram, sizeof(whole.drive.state.ram)));
         /* What it waits for is there */
         whole.drive.state.ram[0x201] = steps.drive.state.ram[0x201] = 0x60;
         ran   = z80_run(a, 90);
         count = 0;
         while (count < 90)
            count += z80_run(b, 1);
         CHECK(ran == count && a->pc == b->pc && a->af[a->af_sel] == b->af[b->af_sel] && !memcmp(a->regs, b->regs, sizeof(a->regs)));
      }
}

/* The same over several runs, with memory that another CPU writes, a port that is another one after some time, and interrupts */
typedef struct waiting
{
   z80_t z80;
   z80_wait_t wait;
   bus_t bus;
   UINT64 time, changes;
   unsigned written;
   UINT8 memory[0x10000];
} waiting_t;

static UINT8 read_waiting(void *object, UINT32 addr)
{
   return ((const waiting_t *)object)->memory[addr & 0xFFFF];
}

static void write_waiting(void *object, UINT32 addr, UINT8 data)
{
   waiting_t *w = (waiting_t *)object;

   if (w->memory[addr & 0xFFFF] != data)
      z80_wait_end(&w->wait);
   w->memory[addr & 0xFFFF] = data;
}

static UINT8 read_waiting_port(void *object, UINT32 addr)
{
   waiting_t *w     = (waiting_t *)object;
   const UINT64 now = w->time + (UINT64)w->z80.ran;

   (void)addr;
   z80_wait_port(&w->wait, &w->z80, now < w->changes ? w->changes - now : ~(UINT64)0);
   return now < w->changes ? 0 : 0x80;
}

/* What is written has to come at the same time: the number has it, and how many there were */
static void write_waiting_port(void *object, UINT32 addr, UINT8 data)
{
   waiting_t *w = (waiting_t *)object;

   z80_wait_end(&w->wait);
   w->written   = w->written * 31 + (unsigned)(w->time + (UINT64)w->z80.ran) + data;
   if (addr & 1)
      w->changes = w->time + (UINT64)w->z80.ran + 1500;
}

static int acknowledge_waiting(z80_t *z80)
{
   z80->int_line = false;
   return Z80_INT_RST_38;
}

static void test_z80_waits_over_runs(void)
{
   static const UINT8 programs[][32] =
   {
      /* IN A,(0); RLCA; JR NC; OUT (1),A; JR */
      { 0x31, 0x00, 0xF0, 0xDB, 0x00, 0x07, 0x30, 0xFB, 0xD3, 0x01, 0x18, 0xF7 },
      /* EI; CALL 18h, where it is LD A,(E201); OR A; RET; then JR Z; OUT (1),A; JR */
      { 0x31, 0x00, 0xF0, 0xFB, 0xCD, 0x18, 0x00, 0x28, 0xFB, 0xD3, 0x01, 0xCD, 0x18, 0x00, 0x18, 0xF4, 0, 0, 0, 0, 0, 0, 0, 0,
        0x3A, 0x01, 0xE2, 0xB7, 0xC9 },
      /* Both, with interrupts disabled */
      { 0x31, 0x00, 0xF0, 0xF3, 0xDB, 0x00, 0x07, 0xD2, 0x0D, 0x00, 0xD3, 0x01, 0xC9, 0x3A, 0x01, 0xE2, 0xB7, 0x28, 0xF1, 0xD3, 0x02,
        0x18, 0xED },
      /* EI; INC (HL) of E300; JR, with nothing to wait for; and EI; HALT; JR */
      { 0x31, 0x00, 0xF0, 0xFB, 0x21, 0x00, 0xE3, 0x34, 0x18, 0xFD },
      { 0x31, 0x00, 0xF0, 0xFB, 0x76, 0x18, 0xFD }
   };
   static waiting_t both[2];
   UINT32 seed = 1;
   unsigned i;
   int n, k, waited;

   for (i = 0; i < sizeof(programs) / sizeof(programs[0]); i++)
   {
      waited = 0;
      for (k = 0; k < 2; k++)
      {
         waiting_t *w   = &both[k];

         memset(w, 0, sizeof(*w));
         bus_init(&w->bus, w);
         w->bus.read8     = read_waiting;
         w->bus.write8    = write_waiting;
         w->bus.io_read8  = read_waiting_port;
         w->bus.io_write8 = write_waiting_port;
         memcpy(w->memory, programs[i], sizeof(programs[i]));
         /* PUSH AF; OUT (2),A; POP AF; EI; RET */
         memcpy(&w->memory[0x38], "\xF5\xD3\x02\xF1\xFB\xC9", 6);
         w->changes       = 3000;
         z80_init(&w->z80, &w->bus, acknowledge_waiting);
      }
      for (n = 0; n < 20000; n++)
      {
         int length, ran[2];

         seed   = seed * 1103515245 + 12345;
         length = 1 + (int)(seed >> 16 & 0xFF);
         for (k = 0; k < 2; k++)
         {
            waiting_t *w = &both[k];

            if ((seed >> 8 & 0x3F) == 0)
               write_waiting(w, 0xE201, (UINT8)(seed >> 24 & 1));
            if ((seed >> 8 & 0x7F) == 5)
               z80_set_int(&w->z80, true);
            ran[k]       = k ? z80_run(&w->z80, length) : z80_wait_run(&w->wait, &w->z80, length);
            w->time     += (UINT64)ran[k];
         }
         waited += both[0].wait.is_waiting;
         CHECK(ran[0] == ran[1] && both[0].written == both[1].written && both[0].z80.pc == both[1].z80.pc);
         CHECK(both[0].z80.af[0] == both[1].z80.af[0] && both[0].z80.sp == both[1].z80.sp && both[0].z80.iff == both[1].z80.iff);
         CHECK(both[0].z80.int_line == both[1].z80.int_line);
      }
      CHECK(!memcmp(both[0].memory, both[1].memory, sizeof(both[0].memory)));
      CHECK(i < 3 ? waited > 5000 : !waited);
   }
}

static void test_motors(void)
{
   static motor_wheel_t wheel, other;
   blockfile_t file;
   size_t size;
   unsigned i;

   start_motor(&wheel, MODEL2_DRIVE_TIMED, timed_program, sizeof(timed_program), true);
   CHECK(model2_drive_replies(&wheel.drive));
   run_motor(&wheel, 0xC0, 3);
   CHECK(wheel.force == 0.0f && model2_drive_read(&wheel.drive) == 0x80);
   run_motor(&wheel, 0x5F, 300);   /* the power is inverted: 20h */
   CHECK(wheel.force < -0.49f && wheel.force > -0.52f && model2_drive_read(&wheel.drive) == 0x80);
   run_motor(&wheel, 0x9F, 300);
   CHECK(wheel.force > 0.49f && wheel.force < 0.52f && model2_drive_read(&wheel.drive) == 0x80);
   wheel.position = 0x40;
   run_motor(&wheel, 0x9F, 2);
   CHECK(model2_drive_read(&wheel.drive) == 0x40);

   /* Daytona USA's gets the centre of the wheel when it says that it is ready */
   for (i = 0; i < 2; i++)
   {
      wheel.drive.is_daytona = i != 0;
      wheel.drive.bus.write8(&wheel.drive, 0xE122, 0);
      wheel.drive.bus.write8(&wheel.drive, 0xE001, 0);
      CHECK(wheel.drive.bus.read8(&wheel.drive, 0xE122) == 0x00);
      wheel.drive.bus.write8(&wheel.drive, 0xE001, 1);
      CHECK(wheel.drive.bus.read8(&wheel.drive, 0xE122) == (i ? 0x80 : 0x00));
   }

   /* The power of the other one is the wrong way round. Commands wait for their frame. */
   start_motor(&wheel, MODEL2_DRIVE_CTC, ctc_program, sizeof(ctc_program), true);
   start_motor(&other, MODEL2_DRIVE_CTC, ctc_program, sizeof(ctc_program), true);
   CHECK(model2_drive_replies(&wheel.drive));
   run_motor(&wheel, 0x37, 2);     /* 19 of 63 */
   CHECK(wheel.force == 38.0f / 127.0f && model2_drive_read(&wheel.drive) == 0x37);
   for (i = 0; i < 20; i++)
      model2_drive_write(&wheel.drive, (UINT8)i);
   open_state(&file, state, true);
   model2_drive_save_state(&wheel.drive, &file);
   CHECK(blockfile_finish(&file));
   size = file.offset;
   open_state(&file, state, false);
   model2_drive_load_state(&other.drive, &file);
   CHECK(!file.error && other.force == wheel.force);
   for (i = 4; i < 20; i++)        /* there is room for 16 */
   {
      model2_drive_run_frame(&wheel.drive);
      model2_drive_run_frame(&other.drive);
      CHECK(model2_drive_read(&other.drive) == i && model2_drive_read(&wheel.drive) == i);
      CHECK(other.force == wheel.force);
   }

   /* Off, which its states are too: they have the same size, and change nothing */
   start_motor(&other, MODEL2_DRIVE_CTC, ctc_program, sizeof(ctc_program), false);
   run_motor(&other, 0xFB, 3);
   CHECK(!model2_drive_replies(&other.drive) && other.force == 0.0f);
   open_state(&file, state, true);
   model2_drive_save_state(&other.drive, &file);
   CHECK(blockfile_finish(&file) && file.offset == size);
   open_state(&file, state, false);
   model2_drive_load_state(&wheel.drive, &file);
   CHECK(model2_drive_replies(&wheel.drive) && model2_drive_read(&wheel.drive) == 19);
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
   test_direct_wheel();
   test_ski();
   test_no_forces();
   test_z80_cycles();
   test_z80_waits();
   test_z80_waits_over_runs();
   test_motors();
   printf(failures ? "devices_test: %u failed\n" : "devices_test: ok\n", failures);
   return failures != 0;
}
