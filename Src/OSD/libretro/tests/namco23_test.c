/*
 * Tests of the Namco System 23: its CPUs, geometry and picture with random programs, whose results are what
 * they were when they did the same as upstream's, and the machine with a program of a few instructions.
 * Run by hand: make check
 *
 * This includes Namco23.c for what is inside of it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Namco23/Namco23.c"

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

static int failures;
static UINT32 seed;
static UINT32 hash;
static UINT8 state[40 << 20], after[40 << 20];
static config_t config;
static unsigned gpu_pictures;

/* Nothing is drawn with a GPU: it is only counted, and what there is for it is checked */
void namco23_render_attach(void *object, const namco23_scene_t *scene) { (void)object; (void)scene; }
int namco23_render_extension(const void *object) { (void)object; return 0; }
void namco23_render_draw(void *object) { (void)object; gpu_pictures++; }
void super_aa_draw(super_aa_t *aa) { (void)aa; }
void video_end_frame(void) { }

static float wheel_force;
void inputs_effect(inputs_t *inputs, const input_t *input, int effect, float force)
{
   (void)inputs;
   CHECK(input && effect == DRIVE_EFFECT_CONSTANT_FORCE);
   wheel_force = force;
}

static UINT32 next_random(void)
{
   seed ^= seed << 13;
   seed ^= seed >> 17;
   seed ^= seed << 5;
   return seed;
}

static void add_to_hash(UINT32 value)
{
   int i;
   for (i = 0; i < 4; i++, value >>= 8)
      hash = (hash ^ (value & 0xFF)) * 16777619u;
}

static void check_hash(const char *name, UINT32 result, UINT32 expected)
{
   if (result == expected)
      return;
   printf("%s: %08X, not %08X\n", name, result, expected);
   failures++;
}

/******************************************************************************
 The R4650
******************************************************************************/

static r4650_t mips;
static UINT32 mips_ram[0x4000];

/* How often it is read where that is steady is not told */
static bool mips_steady(void *object, UINT32 addr) { (void)object; return (addr >> 8 & 1) != 0; }

static UINT32 mips_value(UINT32 addr, UINT32 size)
{
   if (!mips_steady(NULL, addr))
   {
      add_to_hash(addr);
      add_to_hash(size);
   }
   return addr * 2654435761u >> 7;
}

static UINT8  mips_read8(void *object, UINT32 addr)  { (void)object; return (UINT8)mips_value(addr, 1); }
static UINT16 mips_read16(void *object, UINT32 addr) { (void)object; return (UINT16)mips_value(addr, 2); }
static UINT32 mips_read32(void *object, UINT32 addr) { (void)object; return mips_value(addr, 4); }
static void mips_write8(void *object, UINT32 addr, UINT8 data)   { (void)object; add_to_hash(addr); add_to_hash(data); }
static void mips_write16(void *object, UINT32 addr, UINT16 data) { (void)object; add_to_hash(addr); add_to_hash(data); }
static void mips_write32(void *object, UINT32 addr, UINT32 data) { (void)object; add_to_hash(addr); add_to_hash(data); }

/* Of the integers and memory: what an FPU has in NaNs is not the same everywhere */
static UINT32 mips_instruction(void)
{
   const UINT32 r    = next_random();
   const UINT32 kind = next_random() % 100;
   const UINT32 regs = ((r >> 3 & 7) + (r >> 9 & 1) * 24) << 21 | (r >> 14 & 7) << 16;
   const UINT32 imm  = next_random() & 0xFFFF;

   if (kind < 35)                                      /* SPECIAL */
      return regs | (imm & 7) << 11 | (imm >> 3 & 31) << 6 | (imm >> 8 & 63);
   if (kind < 40)                                      /* branches, */
      return 0x04000000 | (regs & 0x03E00000) | (r >> 20 & 31) << 16 | (((imm & 15) - 8) & 0xFFFF);
   if (kind < 48)
      return (4 + (r >> 20 & 3) + (r >> 22 & 1) * 16) << 26 | regs | (((imm & 15) - 9) & 0xFFFF);
   if (kind < 70)                                      /* immediate values, */
      return (8 + (r >> 20 & 7)) << 26 | regs | imm;
   if (kind < 73)
      return (0x18 + (r >> 20) % 5) << 26 | regs | imm;
   if (kind < 94)                                      /* and memory, but for the FPU's */
      return (0x20 + (r >> 20 & 15)) << 26 | (28 + (r >> 24 & 3)) << 21 | (regs & 0x1F0000) | (imm & 0x7FF8);
   if (kind < 97)
      return 0x70000000 | regs | (imm & 7) << 11 | (imm >> 3 & 3);
   return 0x42000018;                                  /* ERET */
}

static UINT32 run_mips(bool saves, bool jit)
{
   static UINT8 saved[sizeof(mips) + 0x1000];
   blockfile_t file;
   bus_t bus;
   int program, i;

   memset(&bus, 0, sizeof(bus));
   bus.read8   = mips_read8;
   bus.read16  = mips_read16;
   bus.read32  = mips_read32;
   bus.write8  = mips_write8;
   bus.write16 = mips_write16;
   bus.write32 = mips_write32;
   seed        = 0x12345678;
   hash        = 2166136261u;
   for (program = 0; program < 200; program++)
   {
      for (i = 0; i < 0x4000; i++)
         mips_ram[i] = mips_instruction();
      r4650_init(&mips, &bus, mips_steady, false);
      r4650_map(&mips, 0, 0x10000, mips_ram, true);
      r4650_map(&mips, 0x0FC00000, 0x10000, mips_ram, true);
      r4650_reset(&mips);
      r4650_use_jit(&mips, jit);
      for (i = 1; i < 32; i++)
      {
         mips.r[i]  = (UINT64)next_random() << 32 | next_random();
         mips.r[i] >>= next_random() & 63;
         if (i >= 28)
            mips.r[i] = i < 30 ? 0x4000 : 0x01000000 + (next_random() & 0x7FF8);
      }
      mips.cp0[12] = 0x2000FC01;
      for (i = 0; i < 20; i++)
      {
         r4650_set_irq(&mips, i & 3, (next_random() & 3) == 0);
         add_to_hash((UINT32)r4650_run(&mips, 1 + (int)(next_random() % 2000)));
         add_to_hash(mips.pc);
         if (saves)
         {
            blockfile_open_write(&file, saved, sizeof(saved));
            r4650_save_state(&mips, &file, "CPU");
            CHECK(blockfile_finish(&file));
            memset(mips.r, 0, sizeof(mips.r));
            mips.pc = 0;
            blockfile_open_read(&file, saved, (size_t)file.offset);
            r4650_load_state(&mips, &file, "CPU");
         }
      }
      for (i = 0; i < 32; i++)
      {
         add_to_hash((UINT32)mips.r[i]);
         add_to_hash((UINT32)(mips.r[i] >> 32));
      }
      for (i = 0; i < 0x4000; i++)
         add_to_hash(mips_ram[i]);
      r4650_free(&mips);
   }
   return hash;
}

/*
 * The recompiler against the interpreter: programs of loops, calls and branches, with the FPU, memory of all kinds and
 * addresses that are mostly right. They write to themselves now and then. After every run, of any length, all has to be
 * the same, and the bus has to have been asked for the same.
 */
#define BOTH_RAM   0x8000               /* words, of which the first half is the program */

static UINT32 both_program(UINT32 at)
{
   static const UINT8 loads[]    = { 0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37, 0x22, 0x26, 0x31, 0x35 };
   static const UINT8 stores[]   = { 0x28, 0x29, 0x2B, 0x2B, 0x3F, 0x2A, 0x2E, 0x39, 0x3D, 0x2B };
   static const UINT8 aligns[]   = { 0, 1, 3, 0, 1, 3, 7, 0, 0, 3, 7, 0, 1, 3, 3, 7, 0, 0, 3, 7, 3 };
   static const UINT8 special[]  = { 0x00, 0x02, 0x03, 0x04, 0x06, 0x07, 0x10, 0x11, 0x12, 0x13, 0x14, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D,
                                     0x1E, 0x1F, 0x20, 0x21, 0x21, 0x21, 0x22, 0x23, 0x23, 0x24, 0x25, 0x25, 0x26, 0x27, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E,
                                     0x2F, 0x38, 0x3A, 0x3B, 0x3C, 0x3E, 0x3F, 0x34 };
   static const UINT8 numbers[]  = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x20, 0x21, 0x24, 0x25 };
   const UINT32 r    = next_random();
   const UINT32 kind = next_random() % 100;
   const UINT32 rs   = (r & 15) << 21;
   const UINT32 rt   = (r >> 4 & 15) << 16;
   const UINT32 rd   = (r >> 8 & 15) << 11;
   const UINT32 sh   = (r >> 12 & 31) << 6;
   const UINT32 back = ((r >> 20 & 31) - 20) & 0xFFFF;
   UINT32 n, kinds;

   if (kind < 30)
      return rs | rt | rd | sh | special[(r >> 17) % sizeof(special)];
   if (kind < 42)
      return (8 + (r >> 20 & 7)) << 26 | rs | rt | (next_random() & 0xFFFF);
   if (kind < 44)
      return 0x64000000 | rs | rt | (next_random() & 0xFFFF);
   if (kind < 46)
      return 0x70000000 | rs | rt | rd | (r >> 17) % 3;
   if (kind < 64)                       /* r16 to r18 are of RAM, r19 and r20 of the bus */
   {
      n = (r >> 20) % (sizeof(loads) + sizeof(stores));
      if (r >> 30 == 3)                 /* LUI first, for an address that is known */
         return 0x3C100000 | (at & 1 ? 0x80000000 >> 16 : 0);
      kinds = (UINT32)(n < sizeof(loads) ? loads[n] : stores[n - sizeof(loads)]);
      return kinds << 26 | (16 + (r >> 26) % 5) << 21 | rt | (kinds == 0x31 || kinds == 0x35 ? 8 << 16 : 0)
           | (next_random() & 0x3FF & ~(UINT32)(next_random() % 200 ? aligns[n] : 0));
   }
   if (kind < 82)
   {
      /* Two different NaNs may be added in any order, but f6 and f7 are only read and never are one */
      const UINT32 ft = (6 + (r >> 2 & 1)) << 16, fs = (r >> 8 & 15) << 11, fd = (r >> 12 & 5) << 6;

      switch (next_random() % 8)
      {
         case 0:  return 0x44000000 | (next_random() % 7) << 21 | rt | (next_random() % 4 ? (r >> 8 & 5) << 11 : 31 << 11);
         case 1:  return 0x44000000 | (16 + (r & 1)) << 21 | ft | fs | 0x30 | (r >> 17 & 15);
         case 2:  return 0x44000000 | (20 + (r & 1)) << 21 | fs | fd | (r & 2 ? 0x20 : 0x21);
         case 3:  return 0x45000000 | (r & 3) << 16 | back;
         default: return 0x44000000 | (16 + (r & 1)) << 21 | ft | fs | fd | numbers[(r >> 17) % sizeof(numbers)];
      }
   }
   if (kind < 92)
      return (4 + (r >> 17 & 3) + (r >> 19 & 1) * 16) << 26 | rs | (r >> 30 ? rt : 0) | back;
   if (kind < 94)
      return 0x04000000 | rs | (r >> 17 & 19) << 16 | back;
   if (kind < 97)
      return 0x08000000 | (r >> 30 & 1) << 26 | (next_random() % (BOTH_RAM / 32));
   if (kind < 98)
      return 0x03E00008 | (r & 1 ? 15 << 11 | 1 : 0);                   /* JR or JALR r31 */
   if (kind < 99)
      return 0x40000000 | (r >> 17 & 1) << 23 | rt | (r & 0x40000 ? 9 : 11) << 11;
   return 0x8E000000 | 15 << 16;
}

static void test_mips_jit(void)
{
   static r4650_t both[2];
   static UINT32 memory[2][BOTH_RAM];
   bus_t bus;
   int program, run, i, k;

   memset(&bus, 0, sizeof(bus));
   bus.read8   = mips_read8;
   bus.read16  = mips_read16;
   bus.read32  = mips_read32;
   bus.write8  = mips_write8;
   bus.write16 = mips_write16;
   bus.write32 = mips_write32;
   seed        = 4650;
   for (program = 0; program < 600; program++)
   {
      for (i = 0; i < BOTH_RAM; i++)
         memory[0][i] = i < BOTH_RAM / 2 ? both_program((UINT32)i) : next_random();
      memory[0][0x180 / 4] = 0x401A7000;                /* an exception goes on behind what has raised it: MFC0 k0, EPC; */
      memory[0][0x184 / 4] = 0x275A0004;                /* ADDIU k0, k0, 4; MTC0 k0, EPC; MTC0 k1, Status; ERET */
      memory[0][0x188 / 4] = 0x409A7000;
      memory[0][0x18C / 4] = 0x42000018;
      memcpy(memory[1], memory[0], sizeof(memory[0]));
      for (k = 0; k < 2; k++)
      {
         r4650_t *c = &both[k];
         r4650_init(c, &bus, mips_steady, (program & 1) != 0);
         r4650_map(c, 0, sizeof(memory[k]), memory[k], true);
         r4650_reset(c);
         r4650_use_jit(c, k != 0);
#ifdef R4650_JIT
         CHECK(!c->jit == !k);
#endif
         c->cp0[12] = 0x2000FC01 | (program & 2 ? 0x04000000 : 0);
         c->fcr31   = program & 4 ? 0x01000000 | (program >> 3 & 3) : 0;
         c->pc      = 0x1000;
         c->next_pc = 0x1004;
      }
      for (i = 1; i < 32; i++)
      {
         UINT64 v = (UINT64)next_random() << 32 | next_random();
         v      >>= next_random() & 63;
         if (next_random() & 1)
            v     = (UINT64)(INT64)(INT32)v;
         if (i >= 16 && i < 19)
            v     = 0xFFFFFFFF80000000ull + 0x10000 + (next_random() & 0xFC00);
         if (i == 18)
            v     = 0x800 + (next_random() & 0x3C00);   /* the program */
         if (i == 19 || i == 20)
            v     = 0x01000000 + (next_random() & 0xFF00);
         if (i == 31)
            v     = 0x1000 + (next_random() & 0x3FFC);
         both[0].r[i] = both[1].r[i] = v;
         /* Numbers of which most are of an ordinary size */
         v            = i == 6 || i == 7 || next_random() & 1 ? (UINT64)(0x3E000000 + (next_random() & 0x83FFFFFF)) << 32 | (0x3E000000 + (next_random() & 0x83FFFFFF))
                                                         : (UINT64)next_random() << 32 | next_random();
         both[0].f[i] = both[1].f[i] = v;
      }
      for (run = 0; run < 40; run++)
      {
         const int length = 1 + (int)(next_random() % (run & 1 ? 30 : 3000));
         const bool irq   = next_random() % 4 == 0;
         const UINT32 at  = 0x400 + next_random() % 0x1000;
         const UINT32 op  = both_program(at);
         UINT32 hashes[2];
         int used[2];

         /* It can be switched off and on, and something else writes to the program */
         if (run == 20 || run == 23)
            r4650_use_jit(&both[1], run == 23);
         for (k = 0; k < 2; k++)
         {
            hash      = 2166136261u;
            memory[k][at] = op;
            r4650_written(&both[k], at * 4);
            r4650_set_irq(&both[k], 2, irq);
            used[k]   = r4650_run(&both[k], length);
            hashes[k] = hash;
         }
         if (     used[0] != used[1] || hashes[0] != hashes[1] || memcmp(&both[0], &both[1], offsetof(r4650_t, reserved))
               || memcmp(memory[0], memory[1], sizeof(memory[0])))
         {
            printf("program %d, run %d, of %d: %d %d, bus %08X %08X, pc %08X %08X\n", program, run, length, used[0], used[1],
                   hashes[0], hashes[1], both[0].pc, both[1].pc);
            for (i = 0; i < 32; i++)
               if (both[0].r[i] != both[1].r[i] || both[0].f[i] != both[1].f[i])
                  printf("   %2d: %016llX %016llX   %016llX %016llX\n", i, (unsigned long long)both[0].r[i], (unsigned long long)both[1].r[i],
                         (unsigned long long)both[0].f[i], (unsigned long long)both[1].f[i]);
            CHECK(false);
            r4650_free(&both[1]);
            return;
         }
      }
      r4650_free(&both[1]);
   }
}

/* A loop that waits and makes random numbers meanwhile is skipped: as it is, and an instruction at a time, which is never skipped */
static void test_mips_seeds(void)
{
   static const UINT32 loop[6]     = { 0x0C000040, 0, 0x3C020000, 0x8C422000, 0x1040FFFB, 0 };
   static const UINT32 function[9] =
      { 0x3C030000, 0x8C632004, 0x00031080, 0x00431021, 0x24420001, 0x3C010000, 0xAC222004, 0x03E00008, 0 };
   static r4650_t both[2];
   static UINT32 memory[2][0x4000];
   bus_t bus;
   bool skipped = false;
   int i, k, n;

   memset(&bus, 0, sizeof(bus));
   bus.read32 = mips_read32;
   seed       = 1;
   for (k = 0; k < 2; k++)
   {
      r4650_init(&both[k], &bus, mips_steady, false);
      r4650_map(&both[k], 0, 0x10000, memory[k], true);
      r4650_reset(&both[k]);
      memcpy(&memory[k][0], loop, sizeof(loop));
      memcpy(&memory[k][0x100 / 4], function, sizeof(function));
      /* After the loop the flag is cleared again: SW zero, 2000(zero); J 0; NOP */
      memory[k][6]          = 0xAC002000;
      memory[k][7]          = 0x08000000;
      memory[k][0x2004 / 4] = 12345;
      both[k].cp0[12]       = 0;
      both[k].pc            = 0;
      both[k].next_pc       = 4;
   }
   for (n = 0; n < 2000; n++)
   {
      const int length = 1 + (int)(next_random() % 3000);
      const bool flag  = next_random() % 8 == 0;

      for (k = 0; k < 2; k++)
      {
         int left = length;

         if (flag)
            memory[k][0x2000 / 4] = 1;
         while (left > 0)
            left -= r4650_run(&both[k], k ? 1 : left);
         CHECK(!left);
      }
      skipped |= both[0].idle.seeds;
      CHECK(both[0].pc == both[1].pc && both[0].next_pc == both[1].next_pc && both[0].time == both[1].time);
      CHECK(!memcmp(both[0].r, both[1].r, sizeof(both[0].r)) && !memcmp(memory[0], memory[1], sizeof(memory[0])));
   }
   CHECK(skipped);
   for (i = 0; i < 2; i++)
      CHECK(!both[i].idle.found);
}

/* What is too small to be a normal number, by the rounding mode */
static void test_mips_flush(void)
{
   static const UINT32 tests[][3] =
   {  /* FCR31, and 1.5 * 2^-126 * 0.5 as it is and negative */
      { 0x00000000, 0x00600000, 0x80600000 },
      { 0x01000000, 0x00000000, 0x80000000 },
      { 0x01000001, 0x00000000, 0x80000000 },
      { 0x01000002, 0x00800000, 0x80000000 },
      { 0x01000003, 0x00000000, 0x80800000 }
   };
   bus_t bus;
   unsigned i;

   memset(&bus, 0, sizeof(bus));
   r4650_init(&mips, &bus, mips_steady, false);
   r4650_map(&mips, 0, 0x10000, mips_ram, true);
   mips_ram[0] = 0x46020002;             /* MUL.S f0, f0, f2 */
   mips_ram[1] = 0x46022102;             /* MUL.S f4, f4, f2 */
   mips_ram[2] = 0x46083180;             /* ADD.S f6, f6, f8: one that is not too small */
   for (i = 0; i < sizeof(tests) / sizeof(tests[0]); i++)
   {
      r4650_reset(&mips);
      mips.cp0[12] = 0x20000000;
      mips.pc      = 0;
      mips.next_pc = 4;
      mips.fcr31   = tests[i][0];
      mips.f[0]    = 0x00C00000;
      mips.f[2]    = 0x3F000000;
      mips.f[4]    = 0x80C00000;
      mips.f[6]    = 0x00800000;
      mips.f[8]    = 0x00800000;
      r4650_run(&mips, 3);
      CHECK((UINT32)mips.f[0] == tests[i][1] && (UINT32)mips.f[4] == tests[i][2] && (UINT32)mips.f[6] == 0x01000000);
   }
}

/******************************************************************************
 The H8s
******************************************************************************/

static h83002_t h83002;
static h83334_t h83334;
static UINT8 h8_ram[0x20000];
static UINT8 h8_rom[0x10000];
static UINT32 h8_events;
static bool h8_quiet;           /* how often something is read or written is only told where it does something */

static bool h8_is_memory(void *object, UINT32 addr) { (void)object; return (addr >> 12 & 1) != 0; }

static UINT8 h8_read8(void *object, UINT32 addr)
{
   if (!h8_quiet || !h8_is_memory(object, addr))
      add_to_hash(addr);
   return h8_ram[addr & 0x1FFFF];
}

static UINT16 h8_read16(void *object, UINT32 addr)
{
   return (UINT16)(h8_read8(object, addr) << 8 | h8_read8(object, addr + 1));
}

static void h8_write8(void *object, UINT32 addr, UINT8 data)
{
   if (!h8_quiet || !h8_is_memory(object, addr))
   {
      add_to_hash(addr);
      add_to_hash(data);
   }
   h8_ram[addr & 0x1FFFF] = data;
}

static void h8_write16(void *object, UINT32 addr, UINT16 data)
{
   h8_write8(object, addr, (UINT8)(data >> 8));
   h8_write8(object, addr + 1, (UINT8)data);
}

static UINT8 h8_event(UINT32 what)
{
   add_to_hash(what);
   return (UINT8)(++h8_events * 2654435761u >> 11);
}

static UINT8 h8_read_port(void *object, unsigned port) { (void)object; return h8_quiet ? (UINT8)(port * 0x35) : h8_event(port); }
static void h8_write_port(void *object, unsigned port, UINT8 data) { (void)object; add_to_hash(port << 8 | data); }
static UINT16 h8_read_analog(void *object, unsigned channel) { (void)object; return (UINT16)(h8_event(channel) << 2); }
static void h8_serial_out(void *object, unsigned channel, UINT8 data) { (void)object; add_to_hash(channel << 9 | data); }
static UINT8 h8_serial_clocked(void *object, unsigned channel, int data) { (void)object; return h8_event(channel << 10 ^ (UINT32)data); }

static void make_h8_program(bool wide)
{
   int i;

   for (i = 0; i < (int)sizeof(h8_ram); i += 2)
   {
      const UINT32 r    = next_random();
      const UINT32 kind = r >> 20;
      h8_ram[i]     = (UINT8)r;
      h8_ram[i + 1] = (UINT8)(r >> 8);
      if (kind < 400)                                  /* registers of its devices, */
      {
         h8_ram[i]     = (UINT8)(0x20 | (r & 0x1F));
         h8_ram[i + 1] = (UINT8)(0x60 + (r >> 8) % 0xA0);
      }
      else if (kind < 600)                             /* branches */
      {
         h8_ram[i]     = (UINT8)(0x40 | (r & 0x0F));
         h8_ram[i + 1] = (UINT8)((r >> 8 & 62) - (h8_quiet ? 52 : 40));
      }
      else if (kind < 700)                             /* and interrupts */
      {
         h8_ram[i]     = 0x06;
         h8_ram[i + 1] = 0x3F;
      }
   }
   for (i = 0; i < 64; i++)
   {
      const UINT32 to = 0x100 + (next_random() & 0xDFFE);
      if (wide)
      {
         h8_ram[i * 4]     = 0;
         h8_ram[i * 4 + 1] = 0;
         h8_ram[i * 4 + 2] = (UINT8)(to >> 8);
         h8_ram[i * 4 + 3] = (UINT8)to;
      }
      else
      {
         h8_ram[i * 2]     = (UINT8)(to >> 8);
         h8_ram[i * 2 + 1] = (UINT8)to;
      }
   }
   memcpy(h8_rom, h8_ram, sizeof(h8_rom));
}

static UINT32 run_h8(bool wide, bool saves, bool skips)
{
   static UINT8 saved[0x4000];
   const h8_t *cpu = wide ? &h83002.cpu : &h83334.cpu;
   blockfile_t file;
   h8_pins_t pins;
   bus_t bus;
   int program, i;

   memset(&bus, 0, sizeof(bus));
   memset(&pins, 0, sizeof(pins));
   bus.read8           = h8_read8;
   bus.read16          = h8_read16;
   bus.write8          = h8_write8;
   bus.write16         = h8_write16;
   pins.read_port      = h8_read_port;
   pins.write_port     = h8_write_port;
   pins.read_analog    = h8_read_analog;
   pins.serial_out     = h8_serial_out;
   pins.serial_clocked = h8_serial_clocked;
   seed                = 0x87654321;
   hash                = 2166136261u;
   h8_events           = 0;
   for (program = 0; program < 200; program++)
   {
      make_h8_program(wide);
      if (wide)
      {
         h83002_init(&h83002, &bus, &pins, h8_rom, sizeof(h8_rom), SERIAL_BIT, 0);
         h83002_skip_idle(&h83002, skips ? h8_is_memory : NULL);
         h83002_reset(&h83002);
      }
      else
      {
         h83334_init(&h83334, &bus, &pins, h8_rom, 0x8000);
         h83334_skip_idle(&h83334, skips ? h8_is_memory : NULL);
         h83334_reset(&h83334);
      }
      for (i = 0; i < 60; i++)
      {
         const UINT32 r = next_random();
         const int time = 1 + (int)(r % 300);
         if (!(r & 0xF000))
         {
            if (wide)
               h83002_serial_in(&h83002, r >> 16 & 1, (UINT8)(r >> 20));
            else
               h83334_serial_in(&h83334, r >> 16 & 1, (UINT8)(r >> 20));
         }
         if (wide && !(r & 0xF0000))
            h83002_set_irq(&h83002, r >> 20 & 3, (r >> 24 & 1) != 0);
         if (wide && !(r & 0xF00000))
            h83002_trigger_adc(&h83002);
         add_to_hash((UINT32)(wide ? h83002_run(&h83002, time) : h83334_run(&h83334, time)));
         add_to_hash(cpu->pc);
         if (!saves)
            continue;
         blockfile_open_write(&file, saved, sizeof(saved));
         if (wide)
            h83002_save_state(&h83002, &file, "CPU");
         else
            h83334_save_state(&h83334, &file, "CPU");
         CHECK(blockfile_finish(&file));
         memset((void *)cpu->er, 0, sizeof(cpu->er));
         blockfile_open_read(&file, saved, (size_t)file.offset);
         if (wide)
            h83002_load_state(&h83002, &file, "CPU");
         else
            h83334_load_state(&h83334, &file, "CPU");
      }
      for (i = 0; i < 8; i++)
         add_to_hash(cpu->er[i]);
      for (i = 0; h8_quiet && i < (int)sizeof(h8_ram); i++)
         add_to_hash(h8_ram[i]);
   }
   return hash;
}

/* Loops that wait are skipped with the same result: short ones, that read memory and the devices and write to memory */
static void test_h8_skips(void)
{
   int i;

   h8_quiet = true;
   for (i = 0; i < 2; i++)
      check_hash(i ? "H8/3002 skips" : "H8/3334 skips", run_h8(i != 0, false, true), run_h8(i != 0, false, false));
   h8_quiet = false;
}

static bool h8_steady(void *object, UINT32 addr) { (void)object; return addr >= 0x80000 && addr < 0x90000; }

/* A loop that waits for a byte from outside, with a timer that goes on: whether it is skipped makes no difference */
static void test_h8_wait(void)
{
   static const UINT8 loop[] =
   {
      0x6A, 0x28, 0x00, 0x08, 0x00, 0x00,              /* mov.b @80000,r0l */
      0x47, 0xF8,                                      /* beq to it */
      0x0A, 0x09, 0x40, 0xF4                           /* inc.b r1l, bra to it */
   };
   static h83002_t chips[2];
   static UINT8 states[2][0x1000];
   h8_pins_t pins;
   bus_t bus;
   int i, k, used[2];

   memset(&bus, 0, sizeof(bus));
   memset(&pins, 0, sizeof(pins));
   bus.read8       = h8_read8;
   bus.read16      = h8_read16;
   bus.write8      = h8_write8;
   bus.write16     = h8_write16;
   pins.write_port = h8_write_port;
   memset(h8_ram, 0, sizeof(h8_ram));
   memset(h8_rom, 0, sizeof(h8_rom));
   h8_rom[2] = 1;
   memcpy(&h8_rom[0x100], loop, sizeof(loop));
   for (k = 0; k < 2; k++)
   {
      h83002_init(&chips[k], &bus, &pins, h8_rom, sizeof(h8_rom), SERIAL_BIT, 0);
      if (k)
         h83002_skip_idle(&chips[k], h8_steady);
      h83002_reset(&chips[k]);
      chips[k].tstr |= 1;
   }
   for (i = 0; i < 400; i++)
   {
      h8_ram[0] = i % 7 == 3;                          /* 80000 */
      for (k = 0; k < 2; k++)
      {
         blockfile_t file;

         hash    = 2166136261u;
         used[k] = h83002_run(&chips[k], 1 + i * 37 % 900);
         CHECK(!k || used[k] < 64 || chips[k].cpu.idle.known);
         blockfile_open_write(&file, states[k], sizeof(states[k]));
         h83002_save_state(&chips[k], &file, "CPU");
         CHECK(blockfile_finish(&file));
      }
      CHECK(used[0] == used[1] && !memcmp(states[0], states[1], sizeof(states[0])));
   }
   CHECK((chips[1].cpu.er[1] & 0xFF) != 0);
}

/******************************************************************************
 The Machine
******************************************************************************/

static UINT32 program[0x1000];
static unsigned at;

size_t rom_set_region_size(const rom_set_t *set, const char *region)
{
   (void)set;
   return !strcmp(region, "maincpu") ? sizeof(program) : !strcmp(region, "textilemapl") ? 0x20000
      : !strcmp(region, "textile") ? NAMCO23_TEXELS : 0;
}

bool rom_set_load_region(rom_set_t *set, const char *region, void *dest, size_t capacity, size_t word, bool needed)
{
   UINT8 *to = (UINT8 *)dest;
   size_t i;

   (void)set;
   (void)word;
   (void)needed;
   if (!strcmp(region, "maincpu"))
      for (i = 0; i < capacity && i < sizeof(program); i++)
         to[i] = (UINT8)(program[i / 4] >> (24 - 8 * (i & 3)));
   else if (!strcmp(region, "subcpu"))                 /* begins at 100, with a branch to itself. In words, the low byte first. */
   {
      to[3]     = 0x01;
      to[0x101] = 0x40;
      to[0x100] = 0xFE;
   }
   return true;
}

/* A rectangle as the CPU can send it */
static void send_quad(namco23_t *m, unsigned depth, unsigned colour, unsigned light, int left, int top, int right, int bottom)
{
   int i;

   namco23_geometry_open_direct(m->geometry, 1);
   namco23_geometry_write_direct(m->geometry, 0);
   namco23_geometry_write_direct(m->geometry, (UINT16)(depth & 0xFFF));
   namco23_geometry_write_direct(m->geometry, (UINT16)(depth >> 12));
   namco23_geometry_write_direct(m->geometry, (UINT16)(colour << 8 | colour >> 8 << 4));     /* above it the mode */
   namco23_geometry_write_direct(m->geometry, 0);
   for (i = 0; i < 4; i++)
   {
      namco23_geometry_write_direct(m->geometry, 0);
      namco23_geometry_write_direct(m->geometry, 0);
      namco23_geometry_write_direct(m->geometry, (UINT16)((i == 1 || i == 2 ? right : left) - 320));
      namco23_geometry_write_direct(m->geometry, (UINT16)((i >= 2 ? bottom : top) - 240));
      namco23_geometry_write_direct(m->geometry, (UINT16)(light << 8 | 0x2E));
      namco23_geometry_write_direct(m->geometry, 0x8000);
   }
}

/* The background as a polygon */
static void clear_screen(namco23_geometry_t *g, int left, int top, int right, int bottom)
{
   int i;

   namco23_geometry_open_direct(g, 1);
   for (i = 0; i < 3; i++)
      namco23_geometry_write_direct(g, i ? 0xFFF : 0);
   namco23_geometry_write_direct(g, 0x7F00);
   namco23_geometry_write_direct(g, 0xFFFF);
   for (i = 0; i < 4; i++)
   {
      namco23_geometry_write_direct(g, 0);
      namco23_geometry_write_direct(g, 0);
      namco23_geometry_write_direct(g, (UINT16)((i == 1 || i == 2 ? right : left) - 320));
      namco23_geometry_write_direct(g, (UINT16)((i >= 2 ? bottom : top) - 240));
      namco23_geometry_write_direct(g, 0x402E);
      namco23_geometry_write_direct(g, 0x8000);
   }
}

static void send_clear(namco23_t *m, int left, int top, int right, int bottom)
{
   clear_screen(m->geometry, left, top, right, bottom);
}

#define PIXEL(x, y) (picture[(y) * NAMCO23_WIDTH + (x)] & 0xFFFFFF)
static UINT32 picture[NAMCO23_PIXELS];

static void set_byte(UINT32 *words, UINT32 addr, UINT8 data)
{
   const int shift = 24 - 8 * (int)(addr & 3);
   words[addr >> 2] = (words[addr >> 2] & ~((UINT32)0xFF << shift)) | (UINT32)data << shift;
}

static void set_colour(namco23_t *m, unsigned pen, UINT32 rgb)
{
   set_byte(m->palette_ram, pen * 2 + 1, (UINT8)(rgb >> 16));
   set_byte(m->palette_ram, pen * 2 + 0x10001, (UINT8)(rgb >> 8));
   set_byte(m->palette_ram, pen * 2 + 0x20001, (UINT8)rgb);
}

static namco23_t *start(const char *name, const char *stepping)
{
   game_t game;
   namco23_t *m;
   int i;

   memset(&game, 0, sizeof(game));
   strcpy(game.name, name);
   strcpy(game.stepping, stepping);
   CHECK(namco23_is_for(&game));
   m = namco23_create(&config);
   CHECK(m && namco23_load(m, &game, NULL));
   namco23_reset(m);
   namco23_set_picture(m, picture, NAMCO23_WIDTH * sizeof(*picture));
   for (i = 0; i < 0x300; i++)
      m->state.mixer[NAMCO23_GAMMA + i] = (UINT8)i;
   for (i = 0; i < 3; i++)
      m->state.mixer[NAMCO23_POLYGON_FADE + i] = 0xFF;
   m->state.mixer[NAMCO23_BACKGROUND]     = 0x01;
   m->state.mixer[NAMCO23_BACKGROUND + 1] = 0x02;
   m->state.mixer[NAMCO23_BACKGROUND + 2] = 0x03;
   m->state.mixer[NAMCO23_LAYERS]         = 7;
   memset(m->text_ram, 0xFF, 128);                     /* tile 0 has nothing, and 1 is all of pen 1 */
   memset(&m->text_ram[32], 0x11, 128);
   return m;
}

/* The CPU counts the blankings at 80001000. What is there is read back by the test. */
static void make_program(void)
{
   static const UINT32 reset[] =
   {
      0x3C08A000,                                      /* LUI   T0, A000 */
      0x24090401,                                      /* ADDIU T1, 0, 0401    (IP2, IE) */
      0x40896000,                                      /* MTC0  T1, SR */
      0x1000FFFF,                                      /* B     to itself */
      0x00000000
   };
   static const UINT32 interrupt[] =
   {
      0x3C1A8000,                                      /* LUI   K0, 8000 */
      0x8F5B1000,                                      /* LW    K1, 1000(K0) */
      0x277B0001,                                      /* ADDIU K1, K1, 1 */
      0xAF5B1000,                                      /* SW    K1, 1000(K0) */
      0x3C1AAD00,                                      /* LUI   K0, AD00 */
      0xA740000A,                                      /* SH    0, 000A(K0) */
      0x42000018                                       /* ERET */
   };
   unsigned i;

   memset(program, 0, sizeof(program));
   memcpy(program, reset, sizeof(reset));
   /* It goes to 80000180, which has nothing yet: a jump there from the reset would need more code */
   for (i = 0; i < sizeof(interrupt) / 4; i++)
      program[0x400 / 4 + i] = interrupt[i];
   at = 0x400 / 4;
}

static void put_handler(namco23_t *m)
{
   memcpy(&m->ram[0x180 / 4], &program[at], 0x20);
}

static void test_machine(void)
{
   static INT16 audio[2 * 2000];
   static UINT32 before[NAMCO23_PIXELS];
   blockfile_t file;
   namco23_t *m;
   unsigned rate, part, i;
   size_t size;

   namco23_audio_rate(NAMCO23_FRAME_RATE, &rate, &part);
   CHECK((double)rate / part > 88199.9 && (double)rate / part < 88200.1);

   make_program();
   m = start("timecrs2", "S23");
   put_handler(m);
   set_colour(m, 0x100, 0x204060);
   set_colour(m, 0x200, 0x300000);
   set_colour(m, 0x300, 0x003000);
   set_colour(m, 0x400, 0x000030);
   set_colour(m, 0x7F01, 0xFFFFFF);
   m->state.mixer[NAMCO23_TEXT_PALETTE] = 0x7F;
   m->state.scroll_x                    = 0x35C;
   m->text_ram[0x1E000 / 4 + 1]         = 0x00010000;  /* the third of the first row */
   for (i = 0; i < 4; i++)
      namco23_run_frame(m, false, audio, i & 1 ? 1472 : 1473);
   CHECK(PIXEL(31, 0) == 0x010203 && PIXEL(32, 0) == 0xFFFFFF && PIXEL(47, 15) == 0xFFFFFF && PIXEL(48, 0) == 0x010203 && PIXEL(32, 16) == 0x010203);
   CHECK(m->ram[0x1000 / 4] == 4);
   CHECK(PIXEL(0, 0) == 0x010203 && PIXEL(639, 479) == 0x010203);

   /* The nearer is on top, and what is sent is there a frame later */
   for (i = 0; i < 2; i++)
   {
      send_clear(m, 0, 0, 640, 480);
      send_quad(m, 100, 1, 0x40, 100, 50, 200, 150);
      send_quad(m, 200, 2, 0x40, 150, 50, 250, 150);
      send_quad(m, 50, 3, 0x80, 120, 60, 130, 70);
      send_quad(m, 300, 4, 0x20, 240, 50, 260, 150);
      namco23_run_frame(m, false, audio, 1472);
   }
   CHECK(PIXEL(150, 100) == 0x204060 && PIXEL(100, 50) == 0x204060 && PIXEL(199, 149) == 0x204060);
   CHECK(PIXEL(99, 100) == 0x010203 && PIXEL(260, 100) == 0x010203 && PIXEL(150, 49) == 0x010203 && PIXEL(150, 150) == 0x010203);
   CHECK(PIXEL(210, 100) == 0x300000 && PIXEL(245, 100) == 0x300000 && PIXEL(255, 100) == 0x000018);
   CHECK(PIXEL(125, 65) == 0x006000 && PIXEL(119, 65) == 0x204060);

   /* One of the mode 1 is over the text, but not where another is nearer */
   for (i = 0; i < 2; i++)
   {
      send_clear(m, 0, 0, 640, 480);
      send_quad(m, 100, 1, 0x40, 20, 0, 40, 8);
      send_quad(m, 200, 0x100 | 2, 0x40, 20, 0, 40, 16);
      namco23_run_frame(m, false, audio, 1472);
   }
   CHECK(PIXEL(35, 4) == 0xFFFFFF && PIXEL(35, 12) == 0x300000 && PIXEL(42, 12) == 0xFFFFFF && PIXEL(25, 4) == 0x204060);

   /* A state goes on as the machine did */
   blockfile_open_write(&file, state, sizeof(state));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file));
   size = (size_t)file.offset;
   for (i = 0; i < 4; i++)
      namco23_run_frame(m, false, audio, 1472);
   memcpy(before, picture, sizeof(before));
   blockfile_open_write(&file, after, sizeof(after));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size);
   m->ram[0x1000 / 4] = 0;
   set_colour(m, 0x100, 0x123456);
   /* and that of one that draws only the last is no other */
   blockfile_open_read(&file, state, size);
   namco23_load_state(m, &file);
   for (i = 0; i < 4; i++)
   {
      namco23_set_picture(m, i == 3 ? picture : NULL, NAMCO23_WIDTH * sizeof(*picture));
      namco23_run_frame(m, false, audio, 1472);
   }
   blockfile_open_write(&file, state, sizeof(state));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size && !memcmp(state, after, size));
   CHECK(!memcmp(before, picture, sizeof(before)) && m->ram[0x1000 / 4] == 12);

   /* A GPU gets each picture that is asked for with all that is in it, and the machine goes on as without one */
   blockfile_open_write(&file, state, sizeof(state));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size);
   for (i = 0; i < 4; i++)
      namco23_run_frame(m, false, audio, 1472);
   blockfile_open_write(&file, after, sizeof(after));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size);
   blockfile_open_read(&file, state, size);
   namco23_load_state(m, &file);
   namco23_set_picture(m, NULL, 0);
   namco23_use_gpu(m);
   namco23_attach_renderers(m, &gpu_pictures, NULL);
   for (i = 0; i < 4; i++)
   {
      send_quad(m, 100, 1, 0x40, 100, 50, 200, 150);
      namco23_run_frame(m, i == 2, audio, 1472);
   }
   CHECK(gpu_pictures == 3 && m->scene.frame->count == 1);
   {
      const namco23_layers_t *layers = namco23_picture_layers(m->scene.picture);
      CHECK(layers->background == 0x010203 && layers->pens[0x100] == 0x204060);
      CHECK(layers->text[31] == NAMCO23_NO_TEXT && layers->text[32] == 1 && layers->text[48] == NAMCO23_NO_TEXT);
      CHECK(layers->text_mix[1][0] == 0xFF00 && layers->text_mix[1][3] == 0);
   }
   blockfile_open_read(&file, state, size);
   namco23_load_state(m, &file);
   for (i = 0; i < 4; i++)
      namco23_run_frame(m, i == 2, audio, 1472);
   blockfile_open_write(&file, state, sizeof(state));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file) && file.offset == size && !memcmp(state, after, size));
   namco23_free(m);
}

/* Each of the two pictures has what was drawn there two frames ago, but where polygons of the game clear it */
static void test_frames(void)
{
   static INT16 audio[2 * 2000];
   static UINT32 before[NAMCO23_PIXELS];
   blockfile_t file;
   namco23_t *m;
   size_t size;
   int i, pass;

   make_program();
   m = start("downhill", "S23");
   set_colour(m, 0x100, 0x204060);
   set_colour(m, 0x200, 0x300000);
   for (i = 0; i < 2; i++)
   {
      send_clear(m, 0, 0, 640, 480);
      send_quad(m, 100, 1, 0x40, 100, 100, 200, 200);
      send_quad(m, 200, 2, 0x40, 400, 100, 500, 200);
      namco23_run_frame(m, false, audio, 1472);
   }
   send_quad(m, 300, 2, 0x40, 150, 100, 250, 200);       /* one behind the others, and nothing is cleared */
   namco23_run_frame(m, false, audio, 1472);
   CHECK(PIXEL(120, 150) == 0x204060 && PIXEL(170, 150) == 0x204060 && PIXEL(220, 150) == 0x010203 && PIXEL(450, 150) == 0x300000);

   /* It is nearer than what there was. That keeps its colours, but the background is what is shown now. */
   set_colour(m, 0x100, 0x111111);
   m->state.mixer[NAMCO23_BACKGROUND] = 0x55;
   send_clear(m, 400, 100, 450, 200);
   blockfile_open_write(&file, state, sizeof(state));
   namco23_save_state(m, &file);
   CHECK(blockfile_finish(&file));
   size = (size_t)file.offset;
   for (pass = 0; pass < 2; pass++)
   {
      namco23_run_frame(m, false, audio, 1472);
      CHECK(PIXEL(120, 150) == 0x204060 && PIXEL(170, 150) == 0x300000 && PIXEL(220, 150) == 0x300000 && PIXEL(300, 150) == 0x550203);
      namco23_run_frame(m, false, audio, 1472);
      CHECK(PIXEL(120, 150) == 0x204060 && PIXEL(220, 150) == 0x010203 + 0x540000);
      CHECK(PIXEL(420, 150) == 0x550203 && PIXEL(470, 150) == 0x300000);
      if (!pass)
         memcpy(before, picture, sizeof(before));
      CHECK(!memcmp(before, picture, sizeof(before)));
      blockfile_open_read(&file, state, size);
      namco23_load_state(m, &file);
   }

   /* A frontend that runs ahead draws only frames that it goes back from */
   for (i = 0; i < 8; i++)
   {
      if (i & 1)
         send_clear(m, 600, 400, 640, 480);
      for (pass = 0; pass < 2; pass++)
      {
         namco23_set_picture(m, pass ? picture : NULL, NAMCO23_WIDTH * sizeof(*picture));
         namco23_run_frame(m, false, audio, 1472);
         if (pass)
            break;
         blockfile_open_write(&file, state, sizeof(state));
         namco23_save_state(m, &file);
         CHECK(blockfile_finish(&file));
      }
      CHECK(PIXEL(300, 150) == 0x550203 && PIXEL(120, 150) == 0x204060);
      namco23_run_frame(m, false, audio, 1472);        /* and the same one twice */
      blockfile_open_read(&file, state, size);
      namco23_load_state(m, &file);
      namco23_run_frame(m, false, audio, 1472);
      CHECK(PIXEL(300, 150) == 0x550203 && PIXEL(120, 150) == 0x204060);
      blockfile_open_read(&file, state, size);
      namco23_load_state(m, &file);
   }

   /* Two frames that are not drawn leave the last one that was */
   for (i = 0; i < 3; i++)
   {
      namco23_set_picture(m, i == 2 ? picture : NULL, NAMCO23_WIDTH * sizeof(*picture));
      namco23_run_frame(m, false, audio, 1472);
   }
   CHECK(PIXEL(300, 150) == 0x550203 && PIXEL(120, 150) == 0x204060);

   /* A clearing polygon has the fade, and only the background is seen through others, with the fade after that */
   m->state.mixer[NAMCO23_BACKGROUND]     = 0x40;
   m->state.mixer[NAMCO23_BACKGROUND + 1] = 0x40;
   m->state.mixer[NAMCO23_BACKGROUND + 2] = 0x40;
   m->state.mixer[NAMCO23_ALPHA]          = 0x7F;
   m->state.mixer[NAMCO23_ALPHA_COLOUR]   = 0x55;
   for (i = 0; i < 2; i++)
   {
      send_clear(m, 0, 0, 640, 480);
      send_quad(m, 200, 2, 0x40, 100, 100, 200, 200);
      send_quad(m, 100, 1, 0x40, 150, 100, 250, 200);
      namco23_run_frame(m, false, audio, 1472);
   }
   CHECK(PIXEL(120, 150) == 0x382020 && PIXEL(170, 150) == 0x282828 && PIXEL(50, 50) == 0x404040);
   m->state.mixer[NAMCO23_FADE_FLAGS]  = 1;
   m->state.mixer[NAMCO23_FADE_FACTOR] = 0x7F;
   namco23_run_frame(m, false, audio, 1472);
   CHECK(PIXEL(50, 50) == 0x202020 && PIXEL(120, 150) == 0x1C1010);
   namco23_free(m);

   /* Games of a System 22.5 have no such polygon: it clears the picture itself */
   m = start("finfurl", "S22.5");
   set_colour(m, 0x100, 0x204060);
   for (i = 0; i < 5; i++)
   {
      if (i < 2)
         send_quad(m, 100, 1, 0x40, 100, 100, 200, 200);
      namco23_run_frame(m, false, audio, 1472);
      CHECK(PIXEL(150, 150) == (i == 1 || i == 2 ? 0x204060u : 0x010203u));
   }
   namco23_free(m);
}

/* Each kind of board runs with its controls, and goes on from a state */
static void test_games(void)
{
   static const char *const games[][2] =
   {
      { "timecrs2v2b", "S23" }, { "panicprk", "S23" }, { "downhill", "S23" }, { "finfurl", "S22.5" }, { "finfurl2", "S23" },
      { "rapidrvr", "S22.5" }, { "gunwars", "SS23" }, { "raceon", "SS23" }, { "500gp", "SS23" }, { "aking", "SS23" },
      { "crszone", "SS23E2" }
   };
   static INT16 audio[2 * 2000];
   blockfile_t file;
   size_t size;
   unsigned game, i;

   make_program();
   for (game = 0; game < sizeof(games) / sizeof(games[0]); game++)
   {
      namco23_t *m = start(games[game][0], games[game][1]);
      set_colour(m, 0x100, 0x204060);
      for (i = 0; i < 3; i++)
      {
         send_quad(m, 100, 1, 0x40, 100, 50, 200, 150);
         namco23_run_frame(m, false, audio, 1472);
      }
      CHECK(PIXEL(10, 10) == 0x010203 && PIXEL(150, 100) == 0x204060);
      blockfile_open_write(&file, state, sizeof(state));
      namco23_save_state(m, &file);
      CHECK(blockfile_finish(&file));
      size = (size_t)file.offset;
      namco23_run_frame(m, false, audio, 1472);
      blockfile_open_write(&file, after, sizeof(after));
      namco23_save_state(m, &file);
      CHECK(blockfile_finish(&file));
      blockfile_open_read(&file, state, size);
      namco23_load_state(m, &file);
      namco23_run_frame(m, false, audio, 1472);
      blockfile_open_write(&file, state, sizeof(state));
      namco23_save_state(m, &file);
      CHECK(blockfile_finish(&file) && file.offset == size && !memcmp(state, after, size));
      namco23_free(m);
   }
}

/******************************************************************************
 Polygons
******************************************************************************/

static void nothing(void *object, bool on) { (void)object; (void)on; }

static void send_long(namco23_geometry_t *g, UINT32 data)
{
   namco23_geometry_write(g, (UINT16)(data >> 16));
   namco23_geometry_write(g, (UINT16)data);
}

static void send_direct(namco23_geometry_t *g, unsigned mode, unsigned stencil)
{
   static const UINT16 places[4][2] = { { 0, 0 }, { 64, 0 }, { 64, 32 }, { 0, 32 } };
   UINT16 words[NAMCO23_DIRECT_WORDS];
   unsigned i;

   memset(words, 0, sizeof(words));
   words[0] = 0x123;
   words[2] = (UINT16)(0x8000 | mode << 4);
   for (i = 0; i < 4; i++)
   {
      words[4 + 6 * i] = (UINT16)(places[i][0] << 4);
      words[5 + 6 * i] = (UINT16)(places[i][1] << 4);
      words[6 + 6 * i] = (UINT16)(places[i][0] - 320);
      words[7 + 6 * i] = (UINT16)(places[i][1] - 240);
   }
   words[8] = (UINT16)(stencil << 7);
   namco23_geometry_open_direct(g, 1);
   namco23_geometry_write_direct(g, 0);
   for (i = 0; i < NAMCO23_DIRECT_WORDS; i++)
      namco23_geometry_write_direct(g, words[i]);
}

/* What of a polygon comes out of the words that make it */
static void test_geometry(void)
{
   static UINT32 points[0x40];
   static UINT16 mixer[0x400];
   int super;

   for (super = 0; super < 2; super++)
   {
      unsigned mode;

      for (mode = 0; mode < 8; mode++)
      {
         namco23_geometry_memory_t memory;
         namco23_geometry_t *g;
         const namco23_frame_t *frame;
         unsigned at = 0x10, i;

         /* A model of one polygon with half of its pixels, and u and v of 0 at the first corner */
         memset(points, 0, sizeof(points));
         points[1]    = at;
         points[at++] = (UINT32)mode << 28 | 0x10000 | 4 << 8;
         points[at++] = 0x400;
         points[at++] = 0;
         for (i = 0; i < 4; i++)
         {
            points[at++] = (i == 1 || i == 2 ? 100 : (UINT32)-100) & 0xFFFFFF;
            points[at++] = (i >= 2 ? 100 : (UINT32)-100) & 0xFFFFFF;
            points[at++] = 0;
         }
         memset(mixer, 0, sizeof(mixer));
         mixer[NAMCO23_LAYERS] = 1;
         memset(&memory, 0, sizeof(memory));
         memory.point_rom   = points;
         memory.point_words = ARRAY_SIZE(points);
         memory.mixer       = mixer;
         memory.is_super    = super != 0;
         memory.interrupt   = nothing;
         memory.flushed     = nothing;
         g = namco23_geometry_create(&memory);
         CHECK(g != NULL);
         namco23_geometry_reset(g);

         namco23_geometry_write(g, 0x4F00 | 18);          /* the focus is in the third line */
         namco23_geometry_write(g, 0x00C8);
         for (i = 0; i < 17; i++)
            namco23_geometry_write(g, 0);
         for (i = 0; i < 2; i++)
         {
            unsigned k;
            namco23_geometry_write(g, 0x4F00 | 18);
            namco23_geometry_write(g, 0x00C8);
            for (k = 0; k < 17; k++)
               namco23_geometry_write(g, i && k == 14 ? 0x28 : i && k == 15 ? 0x4000 : 0);
         }
         namco23_geometry_write(g, 0x004A);
         namco23_geometry_write(g, 0);
         for (i = 0; i < 9; i++)
            namco23_geometry_write(g, i % 4 ? 0 : 0x4000);
         namco23_geometry_write(g, 0x0057);
         namco23_geometry_write(g, 0);
         send_long(g, 0);
         send_long(g, 0);
         send_long(g, 1000);
         namco23_geometry_write(g, 0x4201);               /* u of -4, v of 5 */
         namco23_geometry_write(g, 0xFFFC);
         namco23_geometry_write(g, 0x4301);
         namco23_geometry_write(g, 5);
         namco23_geometry_write(g, 0x8203);
         namco23_geometry_write(g, 1);
         namco23_geometry_write(g, 0);
         namco23_geometry_write(g, 0);
         namco23_geometry_finish(g, 0, false);
         frame = namco23_geometry_finish(g, 0, false);
         CHECK(frame->count == 1);
         if (frame->count == 1)
         {
            CHECK(frame->polygons[0].base[0] == -4.0f && frame->polygons[0].base[1] == 5.0f);
            CHECK(frame->polygons[0].half == (super && mode == 2 ? 0 : 1));
            CHECK(frame->polygons[0].mode == (super ? 0 : mode));
            CHECK(frame->polygons[0].over_text == (!super && mode == 1));
         }

         /* The texture of one that is on the screen already ends where its corners say */
         send_direct(g, mode, mode & 1);
         namco23_geometry_finish(g, 0, false);
         frame = namco23_geometry_finish(g, 0, false);
         CHECK(frame->count == 1);
         if (frame->count == 1)
         {
            const namco23_corner_t *corner = &frame->corners[frame->polygons[0].first];
            CHECK(corner[0].values[1] == 0.0f && corner[0].values[2] == 0.0f);
            CHECK(corner[2].values[1] == 64.0f && corner[2].values[2] == 32.0f);
            CHECK(frame->polygons[0].stencil == (mode & 1) && frame->polygons[0].mode == mode);
         }
         namco23_geometry_free(g);
      }
   }
}

/* No sides, and a focus of @focus pixels */
static void send_window(namco23_geometry_t *g, unsigned focus)
{
   int line, i;

   for (line = 0; line < 3; line++)
   {
      namco23_geometry_write(g, 0x4F00 | 18);
      namco23_geometry_write(g, 0x00C8);
      namco23_geometry_write(g, 0);
      for (i = 0; i < 8; i++)
         send_long(g, line * 8 + i == 23 ? 0x2E0000 | focus : 0);
   }
}

/* Commands with random matrices, vectors and models, where some frames are cleared and others are drawn over those
 * before */
static UINT32 run_polygons(void)
{
   static UINT32 points[0x8000], tiles[0x10000], palette[0xC000], text[0x8000];
   static UINT8 texels[NAMCO23_TEXELS];
   static UINT16 stencil[NAMCO23_STENCIL], mixer[0x400], fog[0x100], scroll[NAMCO23_HEIGHT];
   namco23_geometry_memory_t memory;
   namco23_picture_memory_t video;
   static UINT32 alone[NAMCO23_PIXELS];
   board_bands_t bands;
   namco23_geometry_t *g;
   namco23_picture_t *p;
   namco23_frame_t *frame;
   int others = 0;
   int i, k, n, model, pictures;

   seed = 0x2468ACE1;
   hash = 2166136261u;
   for (i = 0; i < 0x10000; i++)
      tiles[i]   = (next_random() & 0xE001FFFF & ~(UINT32)0xFF) | (next_random() & 0x01FFFF00);
   for (i = 0; i < NAMCO23_TEXELS; i += 4)
   {
      const UINT32 r = next_random();
      texels[i]     = (UINT8)r;
      texels[i + 1] = (UINT8)(r >> 8);
      texels[i + 2] = (UINT8)(r >> 16);
      texels[i + 3] = (UINT8)(r >> 24);
   }
   for (i = 0; i < 0xC000; i++)
      palette[i] = next_random();
   for (i = 0; i < NAMCO23_STENCIL; i++)
      stencil[i] = (UINT16)next_random();
   for (i = 0; i < 0x8000; i++)
      text[i]    = i & 3 ? 0xFFFFFFFF : next_random();
   for (i = 0; i < NAMCO23_HEIGHT; i++)
      scroll[i]  = (UINT16)(0x35C + (next_random() & 15));
   for (i = 0; i < 0x100; i++)
      fog[i]     = (UINT16)(i * 32);
   for (i = 0; i < 0x300; i++)
      mixer[NAMCO23_GAMMA + i] = (UINT8)i;
   for (model = 1; model <= 16; model++)
   {
      n             = model * 0x400;
      points[model] = (UINT32)n;
      for (k = 0; k < 8; k++)
      {
         const UINT32 r = next_random();
         const int x    = (int)(next_random() % 16000) - 8000;
         const int y    = (int)(next_random() % 16000) - 8000;
         points[n++]    = (r & 0x1F000000) | (r & 1) << 21 | (r >> 1 & 3) << 19 | (UINT32)(k == 7) << 16 | 4 << 8;
         points[n++]    = (next_random() & 0x7F000000) | (next_random() & 0x320) | (r >> 4 & 7 ? 0 : 0xC00);
         for (i = 0; i < ((r >> 1 & 3) == 3 ? 4 : 1); i++)
            points[n++] = next_random();
         for (i = 0; i < 4; i++)
         {
            const int size = 1000 + (int)(next_random() % 8000);
            const UINT32 u = next_random();
            points[n++]    = ((UINT32)(x + (i == 1 || i == 2 ? size : -size)) & 0xFFFFFF) | (u & 0x0F0F0000) << 8 | (u & 0x0F000000);
            points[n++]    = ((UINT32)(y + (i >= 2 ? size : -size)) & 0xFFFFFF) | u << 24;
            points[n++]    = ((UINT32)(next_random() % 4000) & 0xFFFFFF) | (u & 0xFF00) << 16;
         }
      }
   }

   memset(&memory, 0, sizeof(memory));
   memory.point_rom   = points;
   memory.point_words = 0x8000;
   memory.mixer       = mixer;
   memory.interrupt   = nothing;
   memory.flushed     = nothing;
   memset(&video, 0, sizeof(video));
   video.texels       = texels;
   video.tiles        = tiles;
   video.tile_mask    = 0xFF00;
   video.stencil      = stencil;
   video.mixer        = mixer;
   video.palette      = palette;
   video.text         = text;
   video.scroll_x     = scroll;
   video.scroll_y     = scroll;
   g = namco23_geometry_create(&memory);
   p = namco23_picture_create(&video);
   memset(&bands, 0, sizeof(bands));
   board_bands_start(&bands, BOARD_BANDS_HELPERS);
   CHECK(g && p);
   namco23_geometry_reset(g);
   send_window(g, 400);
   n = 0;
   for (pictures = 0; pictures < 40; pictures++)
   {
      for (i = 0; i < 0x20; i++)
         mixer[i] = (UINT8)next_random();
      if (pictures & 1)
         mixer[NAMCO23_POLYGON_FADE] = mixer[NAMCO23_POLYGON_FADE + 1] = mixer[NAMCO23_POLYGON_FADE + 2] = 0xFF;
      if (pictures & 2)
         mixer[NAMCO23_ALPHA]        = 0;
      if (pictures & 4)
         mixer[NAMCO23_FADE_FLAGS]   = 0;
      mixer[NAMCO23_LAYERS] = 5;
      if (pictures % 5 == 0)
         clear_screen(g, 0, 0, 640, 480);
      for (k = 0; k < (pictures & 1 ? 30 : 3); k++)
      {
         const UINT32 r = next_random();
         namco23_geometry_write(g, 0x004A);            /* a matrix, */
         namco23_geometry_write(g, (UINT16)(r & 3));
         for (i = 0; i < 9; i++)
            namco23_geometry_write(g, (UINT16)(i % 4 ? next_random() % 0x2000 - 0x1000 : 0x3C00));
         namco23_geometry_write(g, 0x0057);            /* a vector */
         namco23_geometry_write(g, (UINT16)(r & 3));
         send_long(g, (next_random() % 40000 - 20000) & 0xFFFFFF);
         send_long(g, (next_random() % 30000 - 15000) & 0xFFFFFF);
         send_long(g, 5000 + next_random() % 60000);
         namco23_geometry_write(g, 0x4401);            /* the scales, */
         namco23_geometry_write(g, (UINT16)(next_random() % 0x9000 - 0x1000));
         namco23_geometry_write(g, 0x4501);
         namco23_geometry_write(g, (UINT16)(next_random() % 0x9000 - 0x1000));
         namco23_geometry_write(g, 0x4901);
         namco23_geometry_write(g, (UINT16)(next_random() % 0x9000 - 0x1000));
         namco23_geometry_write(g, 0x4A01);
         namco23_geometry_write(g, (UINT16)(r >> 8 & 0x8000));
         if (pictures >= 20)                           /* a viewport, whose depth is a half or a quarter, */
         {
            namco23_geometry_write(g, 0x4F0E);
            namco23_geometry_write(g, 0x0046);
            for (i = 0; i < 13; i++)
               namco23_geometry_write(g, (UINT16)(i == 5 ? 8 | (r >> 20 & 0x50) : 0));
         }
         /* and a model, some of which have one texel */
         namco23_geometry_write(g, (UINT16)(0x8003 | (r >> 16 & 0x180) | (pictures >= 20 && !(r >> 28 & 3) ? 0x400 : 0)));
         namco23_geometry_write(g, (UINT16)(1 + (r >> 4 & 15)));
         namco23_geometry_write(g, (UINT16)(r & 3));
         namco23_geometry_write(g, (UINT16)(r & 3));
      }
      namco23_geometry_set_fog(g, pictures & 8 ? fog : NULL);
      frame = namco23_geometry_finish(g, 0, false);
      namco23_picture_draw(p, NULL, g, frame, alone, NAMCO23_WIDTH * sizeof(*alone));
      namco23_picture_draw(p, &bands, g, frame, picture, NAMCO23_WIDTH * sizeof(*picture));
      CHECK(!memcmp(alone, picture, sizeof(alone)));   /* several threads draw the same */
      n += (int)frame->count;
      for (i = 0; i < NAMCO23_PIXELS; i++)
      {
         add_to_hash(picture[i] & 0xFFFFFF);
         others += picture[i] != picture[0];
      }
   }
   CHECK(n > 1000 && others > 20 * NAMCO23_PIXELS);
   board_bands_stop(&bands);
   namco23_picture_free(p);
   namco23_geometry_free(g);
   return hash;
}

/******************************************************************************
 The motor of Race On!'s wheel
******************************************************************************/

/* The registers and the lines of the machine, without its CPUs */
static namco23_t wheel_machine;
static char said[256];
static unsigned num_said;

static void put_word(UINT8 *rom, int at, int value)
{
   rom[at]     = (UINT8)value;
   rom[at + 1] = (UINT8)(value >> 8);
}

/* The game reads and writes when it is interrupted */
static void run_wheel_frame(const UINT8 *message, unsigned size)
{
   namco23_t *m = &wheel_machine;
   int line;

   if (size)
      write16(m, 0x0E800000, 0xB5);       /* with interrupts for both */
   for (line = 0; line < LINES; line++)
   {
      run_wheel(m);
      if (!(m->state.causes & CAUSE_SERIAL))
         continue;
      if (read16(m, 0x0E800000) & 1)
         said[num_said++ & 0xFF] = (char)read16(m, 0x0E800002);
      if (size)
      {
         write16(m, 0x0E800002, *message++);
         if (!--size)
            write16(m, 0x0E800000, 0x95);
      }
   }
   push_wheel(m);
}

static void test_wheel(void)
{
   static UINT8 rom[NAMCO23_WHEEL_ROM], saved[4096];
   static inputs_t inputs;
   /* A spring to 1FF, with the wheel at 3FF, and a push */
   static const UINT8 spring[10] = { 0xFF, 0xFF, 0xFF, 0x01, 0x40, 0, 0, 0, 0, 0 };
   static const UINT8 push[10]   = { 0xFF, 0xFF, 0xFF, 0x01, 0, 0, 0, 0, 0x7F, 0 };
   namco23_t *m = &wheel_machine;
   blockfile_t file;
   float before;
   int i;

   for (i = -0x100; i < 0x100; i++)
   {
      put_word(rom, 0x1816 + 2 * i, -i * 16);
      put_word(rom, 0x1C16 + 2 * i, -i * 16);
   }
   for (i = 0; i < 0x80; i++)
   {
      put_word(rom, 0x1E16 + 2 * i, i * 64);
      put_word(rom, 0x2016 + 2 * i, i * 64);
      put_word(rom, 0x2216 + 2 * i, i * 64);
      put_word(rom, 0x2316 + 2 * i, (i - 0x80) * 64);
   }
   m->inputs    = &inputs;
   m->main.mask = 0x1FFFFFFF;
   m->wheel.rom = rom;
   namco23_wheel_reset(&m->wheel);
   write16(m, 0x0E800000, 0x03);
   write16(m, 0x0E800000, 0x95);
   CHECK(read16(m, 0x0E800000) == 2);

   run_wheel_frame(NULL, 0);
   CHECK(!num_said);
   m->io.outputs = 0x80;
   for (i = 0; i < 70; i++)
      run_wheel_frame(NULL, 0);
   CHECK(num_said == 6 && !memcmp(said, "E00E00", 6));
   /* It has no force until the power was off once */
   m->io.outputs = 0;
   for (i = 0; i < 5; i++)
      run_wheel_frame(NULL, 0);
   m->io.outputs = 0x80;
   for (i = 0; i < 5; i++)
      run_wheel_frame(NULL, 0);
   CHECK(num_said == 18 && !memcmp(&said[6], "C06C06C01C01", 12) && wheel_force == 0.0f);

   namco23_wheel_turn(&m->wheel, 0x3FF);
   run_wheel_frame(spring, 10);
   run_wheel_frame(NULL, 0);
   CHECK(num_said == 21 && said[18] == 'H' && said[19] == 3);
   /* 64 * 64 * 255 * 16, over 4096 and 64, down */
   CHECK(m->force == -64 && wheel_force < 0.0f);
   before = wheel_force;

   blockfile_open_write(&file, saved, sizeof(saved));
   namco23_wheel_save_state(&m->wheel, &file);
   CHECK(blockfile_finish(&file));

   /* A push ends by itself */
   run_wheel_frame(push, 10);
   run_wheel_frame(NULL, 0);
   CHECK(wheel_force > 0.0f && m->force == 0x7F * 64 * 0x980 / 4096 / 64);
   for (i = 0; i < 10; i++)
      run_wheel_frame(NULL, 0);
   CHECK(wheel_force == 0.0f);

   blockfile_open_read(&file, saved, sizeof(saved));
   namco23_wheel_load_state(&m->wheel, &file);
   run_wheel_frame(NULL, 0);
   run_wheel_frame(NULL, 0);
   CHECK(wheel_force == before);
   m->io.outputs = 0;
   run_wheel_frame(NULL, 0);
   run_wheel_frame(NULL, 0);
   CHECK(wheel_force == 0.0f);
}

/******************************************************************************
 The F2MC-16, and the board of Motocross Go! that has one
******************************************************************************/

static UINT8 f2mc16_memory[0x10000];

static UINT8 f2mc16_test_read(void *object, UINT32 addr)
{
   (void)object;
   return f2mc16_memory[(addr ^ addr >> 8) & 0xFFFF];
}

static void f2mc16_test_write(void *object, UINT32 addr, UINT8 data)
{
   (void)object;
   add_to_hash(addr);
   add_to_hash(data);
}

static UINT8 f2mc16_test_acknowledge(void *object)
{
   (void)object;
   return (UINT8)(next_random() % 3 ? 0 : 11 + next_random() % 30);
}

/* One instruction at a time, each with its own registers */
static UINT32 run_f2mc16(void)
{
   static UINT8 ram[F2MC16_RAM_SIZE];
   f2mc16_bus_t bus;
   f2mc16_t cpu;
   int i, j;

   seed            = 0x12345678;
   hash            = 2166136261u;
   for (i = 0; i < (int)sizeof(f2mc16_memory); i++)
      f2mc16_memory[i] = (UINT8)next_random();
   memset(&bus, 0, sizeof(bus));
   bus.ram         = ram;
   bus.rom         = f2mc16_memory;
   bus.rom_start   = 0xFF0000;
   bus.read        = f2mc16_test_read;
   bus.write       = f2mc16_test_write;
   bus.acknowledge = f2mc16_test_acknowledge;
   f2mc16_init(&cpu, &bus);
   for (i = 0; i < 200000; i++)
   {
      for (j = 0; j < F2MC16_RAM_SIZE; j += 4)
      {
         const UINT32 word = next_random();
         memcpy(&ram[j], &word, 4);
      }
      cpu.a          = next_random();
      cpu.pc         = (UINT16)next_random();
      cpu.usp        = (UINT16)next_random();
      cpu.ssp        = (UINT16)next_random();
      cpu.ps         = (UINT16)next_random();
      cpu.pcb        = 0xFF;
      cpu.dtb        = (UINT8)next_random();
      cpu.usb        = (UINT8)next_random();
      cpu.ssb        = (UINT8)next_random();
      cpu.adb        = (UINT8)next_random();
      cpu.dpr        = (UINT8)next_random();
      cpu.prefix     = (UINT8)next_random();
      cpu.has_prefix = next_random() % 4 == 0;
      cpu.irq_level  = (UINT8)(next_random() & 7);
      cpu.is_stopped = false;
      if (f2mc16_memory[cpu.pc] == 0x6E)  /* a string of up to 64K */
         continue;
      add_to_hash((UINT32)f2mc16_step(&cpu));
      add_to_hash(cpu.a);
      add_to_hash((UINT32)cpu.pcb << 16 | cpu.pc);
      add_to_hash((UINT32)cpu.usp << 16 | cpu.ssp);
      add_to_hash(cpu.ps);
      add_to_hash((UINT32)cpu.dtb << 24 | (UINT32)cpu.usb << 16 | (UINT32)cpu.ssb << 8 | cpu.adb);
      add_to_hash((UINT32)cpu.dpr << 16 | cpu.has_prefix << 8 | cpu.is_stopped);
      for (j = 0; j < F2MC16_RAM_SIZE; j++)
         hash        = (hash ^ ram[j]) * 16777619u;
   }
   return hash;
}

static void hear(void *object, UINT8 data)
{
   (void)object;
   said[num_said++ & 0xFF] = (char)data;
}

/* It says what it hears, and turns the motor the other way each time */
static void test_amc(void)
{
   static const UINT8 program[] =
   {
      0x54, 0x12, 0x10, 0x54, 0x02, 0x10, /* the wire that it has an address on */
      0x54, 0x18, 0x03, 0x54, 0x08, 0x02, /* the motor: to the right, */
      0x54, 0x36, 0x2F, 0x54, 0x37, 0x0F, 0x54, 0x31, 0xA0, /* and on 16 of 64 */
      0x54, 0x19, 0x04, 0x54, 0x09, 0x00, /* it listens */
      0x54, 0x24, 0x09, 0x54, 0x25, 0x13, 0x54, 0x53, 0x0F,
      0x6C, 0x84, 0x27, 0xFC,             /* until there is a byte */
      0x50, 0x26, 0x53, 0xC8, 0x00,       /* which it puts on the lamps, */
      0x54, 0x09, 0x04, 0x51, 0x26,       /* and sends */
      0xA8, 0x00, 0x01, 0x76, 0xE0, 0xFD,
      0x54, 0x09, 0x00,
      0x50, 0x08, 0x36, 0x02, 0x51, 0x08,
      0x60, 0xE1
   };
   static UINT8 rom[NAMCO23_AMC_ROM], saved[80 << 10];
   static namco23_t machine;
   static inputs_t inputs;
   namco23_t *m = &machine;
   blockfile_t file;
   int i;

   memcpy(rom, program, sizeof(program));
   put_word(rom, 0x1FFDC, 0);
   rom[0x1FFDE] = 0xFE;
   m->inputs    = &inputs;
   num_said     = 0;
   namco23_amc_init(&m->amc, rom, NULL, hear);
   namco23_amc_reset(&m->amc);
   CHECK(!m->io.next_ready && !namco23_amc_get_force(&m->amc));
   for (i = 0; i < 100; i++)
      run_amc(m);
   push_wheel(m);
   CHECK(m->io.next_ready && m->force == 16 && wheel_force == 16.0f / 63);

   m->state.port_b = 1;                   /* the sub CPU sends, and then the other board */
   sub_serial_out(m, 0, 0x5A);
   for (i = 0; i < 100; i++)
      run_amc(m);
   push_wheel(m);
   CHECK(num_said == 1 && said[0] == 0x5A && m->amc.state.lamps == 0x5A && m->force == -16);

   blockfile_open_write(&file, saved, sizeof(saved));
   namco23_amc_save_state(&m->amc, &file);
   CHECK(blockfile_finish(&file));
   io_serial_out(m, 0x33);
   for (i = 0; i < 100; i++)
      run_amc(m);
   push_wheel(m);
   CHECK(num_said == 2 && said[1] == 0x33 && m->force == 16);
   blockfile_open_read(&file, saved, sizeof(saved));
   namco23_amc_load_state(&m->amc, &file);
   push_wheel(m);
   CHECK(m->force == -16 && m->amc.state.lamps == 0x5A);
}

int main(void)
{
   check_hash("R4650", run_mips(false, false), 0x049E4BE0);
   check_hash("R4650 recompiler", run_mips(false, true), 0x049E4BE0);
   check_hash("R4650 with states", run_mips(true, false), 0x049E4BE0);
   check_hash("R4650 recompiler with states", run_mips(true, true), 0x049E4BE0);
   check_hash("H8/3002", run_h8(true, false, false), 0xE1F50551);
   check_hash("H8/3002 with states", run_h8(true, true, false), 0xE1F50551);
   test_mips_jit();
   test_mips_seeds();
   test_mips_flush();
   test_h8_wait();
   test_h8_skips();
   check_hash("H8/3334", run_h8(false, false, false), 0xA8D6F3E2);
   check_hash("H8/3334 with states", run_h8(false, true, false), 0xA8D6F3E2);
   test_geometry();
   check_hash("polygons", run_polygons(), 0x192A9A05);
   test_machine();
   test_frames();
   test_games();
   test_wheel();
   check_hash("F2MC-16", run_f2mc16(), 0x06D74842);
   test_amc();
   printf("namco23_test: %s\n", failures ? "FAILED" : "ok");
   return failures != 0;
}
