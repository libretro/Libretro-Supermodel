/* The PowerPC recompiler against the interpreter. Random programs, single
 * random instructions and a loop are run twice, in time slices of random
 * lengths and with interrupts in between: once by the interpreter and once with
 * the recompiler on. After every slice the registers, memory, cycle count and
 * bus accesses have to be the same. On 64-bit Windows the stack is also walked
 * from what a block calls to what called the block.
 *
 * ppc_jit_test [seeds [first seed]]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "CPU/PowerPC/ppc.h"
#include "CPU/PowerPC/Jit/Jit.h"
#include "CPU/Bus.h"
#include "BlockFile.h"
#include "OSD/Logger.h"

#ifdef _WIN32
#include <windows.h>
#endif

void InfoLog(const char *fmt, ...) { (void)fmt; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }

#define RAM_SIZE     0x800000
#define MAX_SLICES   64

static const struct { int code, sub; } ops[] = {
   {31,266}, {31,778}, {31,10}, {31,522}, {31,138}, {31,650}, {14,-1}, {12,-1}, {13,-1},
   {15,-1}, {31,234}, {31,746}, {31,202}, {31,714}, {31,28}, {31,540}, {31,60}, {28,-1},
   {29,-1}, {18,-1}, {16,-1}, {19,528}, {19,16}, {31,0}, {11,-1}, {31,32}, {10,-1},
   {31,26}, {19,257}, {19,129}, {19,289}, {19,225}, {19,33}, {19,449}, {19,417},
   {19,193}, {31,86}, {31,470}, {31,54}, {31,278}, {31,246}, {31,1014}, {31,491},
   {31,1003}, {31,459}, {31,971}, {31,854}, {31,284}, {31,954}, {31,922}, {31,982},
   {19,150}, {34,-1}, {35,-1}, {31,119}, {31,87}, {42,-1}, {43,-1}, {31,375}, {31,343},
   {31,790}, {40,-1}, {41,-1}, {31,311}, {31,279}, {46,-1}, {31,597}, {31,533}, {31,20},
   {31,534}, {32,-1}, {33,-1}, {31,55}, {31,23}, {19,0}, {31,512}, {31,19}, {31,83},
   {31,339}, {31,144}, {31,146}, {31,467}, {31,75}, {31,11}, {7,-1}, {31,235}, {31,747},
   {31,476}, {31,104}, {31,616}, {31,124}, {31,444}, {31,412}, {24,-1}, {25,-1},
   {19,50}, {20,-1}, {21,-1}, {23,-1}, {17,-1}, {31,24}, {31,792}, {31,824}, {31,536},
   {38,-1}, {39,-1}, {31,247}, {31,215}, {44,-1}, {31,918}, {45,-1}, {31,439}, {31,407},
   {47,-1}, {31,725}, {31,661}, {36,-1}, {31,662}, {31,150}, {37,-1}, {31,183},
   {31,151}, {31,40}, {31,552}, {31,8}, {31,520}, {31,136}, {31,648}, {8,-1}, {31,232},
   {31,744}, {31,200}, {31,712}, {31,598}, {31,4}, {3,-1}, {31,316}, {26,-1}, {27,-1},
   /* floating point */
   {48,-1}, {49,-1}, {50,-1}, {51,-1}, {52,-1}, {53,-1}, {54,-1}, {55,-1},
   {31,535}, {31,567}, {31,599}, {31,631}, {31,663}, {31,695}, {31,727}, {31,759}, {31,983},
   {59,18}, {59,20}, {59,21}, {59,22}, {59,24}, {59,25}, {59,28}, {59,29}, {59,30}, {59,31},
   {59,21}, {59,25}, {59,29}, {59,20},
   {63,0}, {63,32}, {63,12}, {63,14}, {63,15}, {63,18}, {63,20}, {63,21}, {63,22}, {63,23},
   {63,25}, {63,26}, {63,28}, {63,29}, {63,30}, {63,31}, {63,40}, {63,72}, {63,136}, {63,264},
   {63,583}, {63,70}, {63,38}, {63,711}, {63,134}, {63,64}, {63,21}, {63,25}, {63,29}, {63,0}
};

static UINT32 *ram;
static UINT32 rs_hi, rs_lo;         /* generator */
static UINT32 bus_hash, bus_count;

static UINT32 mix(UINT32 x)
{
   x ^= x >> 16;
   x *= 0x7FEB352Du;
   x ^= x >> 15;
   x *= 0x846CA68Bu;
   return x ^ (x >> 16);
}

static UINT32 rnd(void)
{
   rs_lo = rs_lo * 1664525u + 1013904223u;
   rs_hi = mix(rs_hi + rs_lo);
   return rs_hi;
}

/* What a function may leave in the registers it does not have to keep is up to the compiler.
 * This leaves nothing: a block that counts on more does not get away with it. */
static void wipe_registers(void)
{
#if defined(__GNUC__) && defined(__x86_64__)
   __asm__ __volatile__(
         "pcmpeqd %%xmm0, %%xmm0\n\tmovdqa %%xmm0, %%xmm1\n\tmovdqa %%xmm0, %%xmm2\n\t"
         "movdqa %%xmm0, %%xmm3\n\tmovdqa %%xmm0, %%xmm4\n\tmovdqa %%xmm0, %%xmm5\n\t"
         "movdqa %%xmm0, %%xmm6\n\tmovdqa %%xmm0, %%xmm7\n\tmovdqa %%xmm0, %%xmm8\n\t"
         "movdqa %%xmm0, %%xmm9\n\tmovdqa %%xmm0, %%xmm10\n\tmovdqa %%xmm0, %%xmm11\n\t"
         "movdqa %%xmm0, %%xmm12\n\tmovdqa %%xmm0, %%xmm13\n\tmovdqa %%xmm0, %%xmm14\n\t"
         "movdqa %%xmm0, %%xmm15"
         : : : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9",
         "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
#elif defined(__GNUC__) && defined(__SSE2__)
   __asm__ __volatile__(
         "pcmpeqd %%xmm0, %%xmm0\n\tmovdqa %%xmm0, %%xmm1\n\tmovdqa %%xmm0, %%xmm2\n\t"
         "movdqa %%xmm0, %%xmm3\n\tmovdqa %%xmm0, %%xmm4\n\tmovdqa %%xmm0, %%xmm5\n\t"
         "movdqa %%xmm0, %%xmm6\n\tmovdqa %%xmm0, %%xmm7"
         : : : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7");
#elif defined(__GNUC__) && defined(__aarch64__)
   __asm__ __volatile__(
         "mov x3, #-1\n\tmov x4, x3\n\tmov x5, x3\n\tmov x6, x3\n\tmov x7, x3\n\tmov x8, x3\n\t"
         "mov x9, x3\n\tmov x10, x3\n\tmov x11, x3\n\tmov x12, x3\n\tmov x13, x3\n\tmov x14, x3\n\t"
         "mov x15, x3\n\tfmov d0, x3\n\tfmov d1, x3\n\tfmov d2, x3"
         : : : "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15",
         "d0", "d1", "d2");
#endif
}

/* What is not RAM: reads give a value made from the address, writes are hashed */
static UINT32 bus_value(UINT32 addr, unsigned size)
{
   bus_count++;
   wipe_registers();
   return mix((addr << 3) | size);
}

static void bus_note(UINT32 addr, UINT32 data, unsigned size)
{
   bus_count++;
   wipe_registers();
   bus_hash = mix(bus_hash ^ data ^ mix(addr + size));
   /* Devices ask for the time */
   bus_hash = mix(bus_hash ^ (UINT32)ppc_get_total_cycles());
}

#define IN_RAM(a, n) ((a) < RAM_SIZE - (n))

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64)) && defined(PPC_JIT)
/* From a function that a block has called, through the block, to the program again. That is
 * the way of a debugger, and it only gets there if Windows knows of the block's stack. */
static unsigned walks, walks_lost;

static void walk_stack(void)
{
   const DWORD64 program = (DWORD64)(size_t)GetModuleHandleA(NULL);
   bool in_block = false, back = false, done = false;
   CONTEXT context;
   unsigned i;

   if (walks == 1000)
      return;
   RtlCaptureContext(&context);
   for (i = 0; i < 32 && context.Rip && !done; i++)
   {
      DWORD64 image = 0, frame;
      PVOID data;
      MEMORY_BASIC_INFORMATION memory;
      const bool made = VirtualQuery((LPCVOID)(size_t)context.Rip, &memory, sizeof(memory))
            && memory.Type == MEM_PRIVATE;          /* not of a file */
      PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(context.Rip, &image, NULL);

      if (!function)
      {
         /* One that calls nothing: only the return address is on the stack */
         image        = 0;
         context.Rip  = *(DWORD64 *)(size_t)context.Rsp;
         context.Rsp += 8;
      }
      else
         RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, function, &context, &data, &frame, NULL);
      /* What comes after the block is what called it */
      done     = in_block;
      back     = in_block && image == program;
      in_block = in_block || made;
   }
   if (in_block)
   {
      walks++;
      walks_lost += !back;
   }
}
#else
#define walk_stack() ((void)0)
#endif

static UINT8 read8(void *o, UINT32 a)
{
   (void)o;
   return IN_RAM(a, 0) ? ((UINT8 *)ram)[a ^ 3] : (UINT8)bus_value(a, 1);
}

static UINT16 read16(void *o, UINT32 a)
{
   if (a & 1)
      return (UINT16)((read8(o, a) << 8) | read8(o, a + 1));
   if (IN_RAM(a, 1))
   {
      UINT16 v;
      memcpy(&v, (UINT8 *)ram + (a ^ 2), 2);
      return v;
   }
   return (UINT16)bus_value(a, 2);
}

static UINT32 read32(void *o, UINT32 a)
{
   if (a & 3)
      return ((UINT32)read16(o, a) << 16) | read16(o, a + 2);
   return IN_RAM(a, 3) ? ram[a / 4] : bus_value(a, 4);
}

static UINT64 read64(void *o, UINT32 a)
{
   UINT64 v = read32(o, a);
   return (v << 32) | read32(o, a + 4);
}

static void write8(void *o, UINT32 a, UINT8 d)
{
   (void)o;
   if (IN_RAM(a, 0))
      ((UINT8 *)ram)[a ^ 3] = d;
   else
      bus_note(a, d, 1);
}

static void write16(void *o, UINT32 a, UINT16 d)
{
   if (a & 1)
   {
      write8(o, a, (UINT8)(d >> 8));
      write8(o, a + 1, (UINT8)d);
   }
   else if (IN_RAM(a, 1))
      memcpy((UINT8 *)ram + (a ^ 2), &d, 2);
   else
      bus_note(a, d, 2);
}

static void write32(void *o, UINT32 a, UINT32 d)
{
   walk_stack();
   if (a & 3)
   {
      write16(o, a, (UINT16)(d >> 16));
      write16(o, a + 2, (UINT16)d);
   }
   else if (IN_RAM(a, 3))
      ram[a / 4] = d;
   else
      bus_note(a, d, 4);
}

static void write64(void *o, UINT32 a, UINT64 d)
{
   write32(o, a, (UINT32)(d >> 32));
   write32(o, a + 4, (UINT32)d);
}

static UINT32 hash_words(const void *data, size_t size, UINT32 h)
{
   const UINT8 *p = (const UINT8 *)data;
   size_t i;
   for (i = 0; i + 4 <= size; i += 4)
   {
      UINT32 w;
      memcpy(&w, p + i, 4);
      h = (h ^ w) * 0x01000193u;
      h ^= h >> 15;
   }
   return h;
}

static UINT8 state[65536], fresh[65536];

static void save_state(UINT8 *to)
{
   blockfile_t file;
   memset(to, 0, sizeof(state));
   blockfile_open_write(&file, to, sizeof(state));
   ppc_save_state(&file);
   blockfile_finish(&file);
}

static UINT32 state_hash(void)
{
   save_state(state);
   return hash_words(state, sizeof(state), 1);
}

static UINT32 instruction(int fp)
{
   UINT32 k = rnd() % 100;
   if (k < 8)     /* bc, mostly a little way forward */
   {
      int d = (int)(rnd() % 12) + 1;
      UINT32 bo;
      if (rnd() % 60 == 0)
         d = -(int)(rnd() % 8);
      bo = (rnd() % 3 == 0) ? (rnd() & 0x1e) : ((rnd() & 1) ? 12 : 4);
      return 16u << 26 | bo << 21 | (rnd() & 31) << 16 | ((UINT32)(d * 4) & 0xfffc) | (rnd() % 10 == 0);
   }
   if (k < 9)     /* b, bl */
   {
      int d = (int)(rnd() % 12) + 1;
      return 18u << 26 | (UINT32)(d * 4) | (rnd() % 4 == 0);
   }
   for (;;)
   {
      int j = (int)(rnd() % (sizeof(ops) / sizeof(ops[0])));
      UINT32 c = (UINT32)ops[j].code;
      int s = ops[j].sub;
      UINT32 r;
      if (c == 17 || c == 16 || c == 18 || c == 3 || (c == 19 && s == 50))
         continue;
      if (!fp && (c == 59 || c == 63 || (c >= 48 && c <= 55)
            || (c == 31 && s >= 535 && s <= 983 && (s & 31) == 23 && s != 791)))
         continue;
      /* Not much that changes the rounding or the exceptions */
      if (c == 63 && (s == 70 || s == 38 || s == 711 || s == 134) && rnd() % 8)
         continue;
      /* No mtmsr, tw, mtsr, mtsrin; little of mtspr, mfsr, mfsrin */
      if (c == 31 && (s == 146 || s == 4 || s == 210 || s == 242))
         continue;
      if (c == 31 && (s == 467 || s == 595 || s == 659) && rnd() % 20)
         continue;
      /* Not many bclr and bcctr: they tend to leave the program */
      if (c == 19 && (s == 16 || s == 528) && rnd() % 6)
         continue;
      r = rnd();
      /* stwu, stbu, sthu and those with x: more often of the register that has the address */
      if (     (c == 37 || c == 39 || c == 45 || (c == 31 && (s == 183 || s == 247 || s == 439)))
            && rnd() % 4 == 0)
         r = (r & ~0x3e00000u) | (r & 0x1f0000) << 5;
      if (s < 0)
         return c << 26 | (r & 0x3ffffff);
      if (c == 31 && (s == 467 || s == 339))
      {
         static const int spr[] = { 1, 8, 9, 272, 273, 22, 287 };
         UINT32 x = (UINT32)spr[rnd() % (s == 467 ? 6 : 7)];
         return c << 26 | (r & 0x3e00000) | (x & 31) << 16 | (x >> 5) << 11 | (UINT32)s << 1;
      }
      if ((c == 59 || c == 63) && (s == 23 || s == 25 || (s >= 28 && s <= 31)))
         return c << 26 | (r & 0x3ffffc0) | ((UINT32)s << 1) | (r % 8 == 0);
      if (c == 59 || c == 63)
         return c << 26 | (r & 0x3fff800) | (UINT32)s << 1 | (r % 8 == 0);
      return c << 26 | (r & 0x3fff800) | (UINT32)s << 1 | (r & 1);
   }
}

/* Functions that are called and return in all the ways there are, and now and then a
 * write to their code. Half of them have addresses that a cache of addresses can only
 * keep one of. The program starts at @p. */
static UINT32 function_address(UINT32 i)
{
   return i < 8 ? 0x20000 + i * 0x2000 : 0x40000 + i * 0x40;
}

/* lis r, ori r */
static UINT32 load_address(UINT32 p, UINT32 r, UINT32 address)
{
   ram[p++] = 15u << 26 | r << 21 | address >> 16;
   ram[p++] = 24u << 26 | r << 21 | r << 16 | (address & 0xffff);
   return p;
}

static void make_calls(UINT32 p)
{
   const UINT32 first = p;
   UINT32 i, n;

   for (i = 0; i < 16; i++)
   {
      UINT32 at = function_address(i) / 4;

      for (n = 1 + rnd() % 5; n; n--)
      {
         const UINT32 a = 14 + rnd() % 8, b = 14 + rnd() % 8, c = 14 + rnd() % 8;
         switch (rnd() % 4)
         {
            case 0:  ram[at++] = 14u << 26 | a << 21 | b << 16 | (rnd() & 0xffff); break;       /* addi */
            case 1:  ram[at++] = 31u << 26 | a << 21 | b << 16 | c << 11 | 266 << 1; break;     /* add */
            case 2:  ram[at++] = 31u << 26 | a << 21 | b << 16 | c << 11 | 316 << 1; break;     /* xor */
            default: ram[at++] = 11u << 26 | b << 16 | (rnd() & 0xffff); break;                 /* cmpwi */
         }
      }
      if (rnd() % 3 == 0)
         ram[at++] = 19u << 26 | (rnd() % 2 ? 12u : 4u) << 21 | (rnd() % 3) << 16 | 16 << 1;    /* bltlr and so on */
      if (rnd() % 3 == 0 && i < 15)
      {
         at        = load_address(at, 11, function_address(i + 1 + rnd() % (15 - i)));
         ram[at++] = 31u << 26 | 11u << 21 | 9u << 16 | 467 << 1;                               /* mtctr r11 */
         ram[at++] = 19u << 26 | 20u << 21 | 528 << 1;                                          /* bctr */
      }
      else
         ram[at++] = 19u << 26 | 20u << 21 | 16 << 1;                                           /* blr */
   }
   for (i = 0; i < 64; i++)
   {
      const UINT32 target = function_address(rnd() % 16);
      switch (rnd() % 8)
      {
         case 0:
            p        = load_address(p, 10, target);
            ram[p++] = 32u << 26 | 9u << 21 | 10u << 16;                                        /* lwz r9, 0(r10) */
            ram[p++] = 36u << 26 | 9u << 21 | 10u << 16;                                        /* stw r9, 0(r10) */
            break;
         case 1:
         case 2:
         case 3:
            p        = load_address(p, 11, target);
            ram[p++] = 31u << 26 | 11u << 21 | 9u << 16 | 467 << 1;
            ram[p++] = 19u << 26 | 20u << 21 | 528 << 1 | 1;                                    /* bctrl */
            break;
         case 4:
            p        = load_address(p, 11, target);
            ram[p++] = 31u << 26 | 11u << 21 | 8u << 16 | 467 << 1;                             /* mtlr r11 */
            ram[p++] = 19u << 26 | 20u << 21 | 16 << 1 | 1;                                     /* blrl */
            break;
         default:
            ram[p] = 18u << 26 | ((target - p * 4) & 0x3fffffc) | 1;                            /* bl */
            p++;
            break;
      }
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
}

/* A loop that changes instructions of its own, each time to another, by a word or a byte.
 * They can be the next one or some way before or after, with a jump between them or not,
 * and data is written right next to the code. */
static void make_patches(UINT32 p)
{
   UINT32 patched[8], patch[8];
   const UINT32 first = p;
   UINT32 i, n;

   for (i = 0; i < 8; i++)
   {
      patch[i] = p;
      p       += 6;                                                     /* put there below */
      for (n = rnd() % 20; n; n--)
      {
         const UINT32 a = 14 + rnd() % 8, b = 14 + rnd() % 8;
         ram[p++] = rnd() % 8 ? 14u << 26 | a << 21 | b << 16 | (rnd() & 0xffff)      /* addi */
            : 18u << 26 | 4;                                                          /* to the next one */
      }
      patched[i] = p;
      ram[p++]   = 14u << 26 | 14u << 21 | 15u << 16;                   /* addi r14, r15, 0 */
      if (rnd() % 2)
      {
         /* A word of data in the middle of it, and one after it */
         ram[p]   = 18u << 26 | 8;
         ram[p+1] = 0;
         ram[p+2] = 36u << 26 | 14u << 21 | (p * 4 + 4);                /* stw r14, to the data */
         p       += 3;
      }
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
   for (i = 0; i < 8; i++)
   {
      const UINT32 at = patched[rnd() % 8] * 4;
      p        = load_address(patch[i], 10, at);
      ram[p++] = 32u << 26 | 11u << 21 | 10u << 16;                     /* lwz r11, 0(r10) */
      ram[p++] = 14u << 26 | 11u << 21 | 11u << 16 | (1 + rnd() % 100); /* addi r11, r11 */
      ram[p++] = 28u << 26 | 11u << 21 | 12u << 16 | 0xff;              /* andi. r12, r11, 0xff */
      ram[p++] = 38u << 26 | 12u << 21 | 10u << 16 | 3;                 /* stb r12, 3(r10) */
      if (rnd() % 2)
         ram[p - 1] = 44u << 26 | 12u << 21 | 10u << 16 | 2;            /* sth r12, 2(r10) */
   }
}

/* Arithmetic with few registers that keeps looking at what it leaves in FPSCR, each time
 * into a place of its own. In between are instructions that replace a result without a word
 * about it there, branches, other ways to round and writes to the code. */
static void make_looks(UINT32 p)
{
   static const UINT16 moves[] = { 72, 40, 136, 264, 15, 14 };   /* fmr, fneg, fnabs, fabs, fctiwz, fctiw */
   static const UINT8 sums[]  = { 18, 20, 21, 25, 28, 29, 30, 31 };
   const UINT32 first = p;
   UINT32 i;

   for (i = 0; i < 1024; i++)
   {
      const UINT32 t = rnd() % 4, a = rnd() % 8, b = rnd() % 8, c = rnd() % 8;
      const UINT32 k = rnd() % 36;

      if (k >= 32)
      {
         /* What is not RAM: lwz, stw, lfs, stfd, lmw, stmw */
         static const UINT32 kinds[] = { 32, 36, 48, 54, 46, 47 };
         const UINT32 kind = kinds[rnd() % 6];
         ram[p++] = 15u << 26 | 10u << 21 | 0xF000;                                      /* lis r10 */
         ram[p++] = kind << 26 | (kind == 48 || kind == 54 ? t : 28u) << 21 | 10u << 16 | 8 * (rnd() % 64);
      }
      else if (k < 12)
      {
         const UINT32 sub = sums[rnd() % 8];
         ram[p++] = (rnd() % 2 ? 59u : 63u) << 26 | t << 21 | a << 16
            | (sub != 25 ? b << 11 : 0) | (sub >= 25 ? c << 6 : 0) | sub << 1;
      }
      else if (k < 15)
         ram[p++] = 63u << 26 | t << 21 | b << 11 | (UINT32)moves[rnd() % 6] << 1;
      else if (k < 16)
         ram[p++] = 63u << 26 | t << 21 | b << 11 | 264u << 1;
      else if (k < 18)
         ram[p++] = 63u << 26 | t << 21 | a << 16 | b << 11 | c << 6 | 23 << 1;          /* fsel */
      else if (k < 19)
      {
         static const UINT32 others[] = { 63u << 26 | 12 << 1, 59u << 26 | 24 << 1, 63u << 26 | 26 << 1 };
         ram[p++] = others[rnd() % 3] | t << 21 | b << 11;                               /* frsp, fres, frsqrte */
      }
      else if (k < 20)
         ram[p++] = 63u << 26 | (rnd() % 8) << 23 | a << 16 | b << 11;                   /* fcmpu */
      else if (k < 21)
      {
         ram[p++] = 48u << 26 | t << 21 | (0x2000 + 4 * (rnd() % 32));                   /* lfs */
         if (rnd() % 2)
         {
            ram[0x2200 / 4 + i % 64] = mix(i) % 0x28000000 + 0x28000000                  /* tiny to huge */
               + (rnd() % 2 << 31);
            ram[p++] = 48u << 26 | t << 21 | (0x2200 + 4 * (i % 64));                    /* lfs */
            ram[p++] = 63u << 26 | t << 21 | t << 11 | (rnd() % 4 ? 14u : 15u) << 1;     /* fctiw, fctiwz */
            p        = load_address(p, 10, 0x100004 + 8 * i);
            ram[p++] = 31u << 26 | t << 21 | 10u << 11 | 983u << 1;                      /* stfiwx */
         }
      }
      else if (k < 22)
      {
         p        = load_address(p, 10, 0x2000 + 8 * (rnd() % 16));
         ram[p++] = 31u << 26 | t << 21 | 10u << 11 | (rnd() % 2 ? 535u : 599u) << 1;    /* lfsx, lfdx */
      }
      else if (k < 23)
         ram[p++] = 50u << 26 | t << 21 | (0x2100 + 8 * (rnd() % 16));                   /* lfd */
      else if (k < 25)
         ram[p++] = 16u << 26 | (rnd() % 2 ? 12u : 4u) << 21 | (rnd() % 32) << 16
            | 4 * (1 + rnd() % 5);                                                       /* bc */
      else if (k < 26)
         ram[p++] = 63u << 26 | 7 << 23 | (rnd() % 2 ? rnd() % 4 : 0) << 12 | 134 << 1;  /* mtfsfi */
      else if (k < 27)
      {
         p        = load_address(p, 10, (first + rnd() % 1024) * 4);
         ram[p++] = 32u << 26 | 9u << 21 | 10u << 16;                                    /* lwz r9, 0(r10) */
         ram[p++] = 63u << 26 | t << 21 | a << 16 | b << 11 | 21 << 1;                   /* fadd */
         ram[p++] = 36u << 26 | 9u << 21 | 10u << 16;                                    /* stw r9, 0(r10) */
      }
      else
      {
         ram[p++] = 63u << 26 | 9u << 21 | 583 << 1;                                     /* mffs f9 */
         ram[p++] = 15u << 26 | 11u << 21 | 0x10;                                        /* lis r11, 0x10 */
         ram[p++] = 54u << 26 | 9u << 21 | 11u << 16 | 8 * i;                            /* stfd f9, 8 * i(r11) */
      }
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
}

/* Many registers written and read at once, at all kinds of places: in RAM, at its end and
 * across it, not aligned, not in RAM, and on the program itself with what is there. In
 * between the registers get used, and CR is read and written as a whole. */
static void make_saves(UINT32 p)
{
   const UINT32 first = p;
   UINT32 i;

   for (i = 0; i < 512; i++)
   {
      const UINT32 a = 11 + rnd() % 21, b = 11 + rnd() % 21, c = 11 + rnd() % 21;
      const UINT32 r = 11 + rnd() % 21;
      const UINT32 k = rnd() % 16;
      UINT32 at      = 0x100000 + rnd() % 256 * 4;

      if (k < 7)
      {
         const UINT32 where = rnd() % 16;
         if (where == 0)
            at = 0x800000 - rnd() % 40 * 4;
         else if (where == 1)
            at += 1 + rnd() % 3;
         else if (where == 2)
            at += 0xF0000000u;
         else if (where < 5)
            at = (first + rnd() % 1500) * 4;
         p = load_address(p, 10, at);
         if (where >= 3 && where < 5)
            ram[p++] = 46u << 26 | r << 21 | 10u << 16;                                  /* lmw, and back */
         ram[p++] = (where >= 3 && where < 5 ? 47u : 46u + rnd() % 2) << 26 | r << 21 | 10u << 16;
      }
      else if (k < 8)
         ram[p++] = (46u + rnd() % 2) << 26 | (rnd() % 32) << 21 | (0x2400 + rnd() % 64 * 4);
      else if (k < 10)
         ram[p++] = 31u << 26 | a << 21 | b << 16 | c << 11 | 266 << 1 | rnd() % 2;      /* add */
      else if (k < 12)
         ram[p++] = 14u << 26 | a << 21 | b << 16 | (rnd() & 0xffff);                    /* addi */
      else if (k < 13)
         ram[p++] = 11u << 26 | (rnd() % 8) << 23 | a << 16 | (rnd() & 0xffff);          /* cmpwi */
      else if (k < 14)
         ram[p++] = 31u << 26 | a << 21 | 19 << 1;                                       /* mfcr */
      else if (k < 15)
         ram[p++] = 31u << 26 | a << 21 | (rnd() & 0xff) << 12 | 144 << 1;               /* mtcrf */
      else
         ram[p++] = 16u << 26 | (rnd() % 2 ? 12u : 4u) << 21 | (rnd() % 32) << 16
            | 4 * (1 + rnd() % 5);                                                       /* bc */
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
}

/* A loop that writes many words at once over code of its own, one of two versions each time.
 * The code is among data that is written with it, so that it can be in any of the lines that
 * the write is to, and may be the next to run. One write that is noticed has all blocks
 * discarded, so that in half of the programs there is only one. */
static void make_loads(UINT32 p)
{
   const UINT32 first = p;
   const UINT32 count = rnd() % 2 ? 1 : 48;
   UINT32 i, k, n;

   for (i = 0; i < count; i++)
   {
      const bool alone    = count == 1 || rnd() % 2;                     /* in lines without any other code */
      const UINT32 words  = alone ? 21 - (rnd() % 2 ? 0 : rnd() % 8) : 1 + rnd() % 21;         /* up to r11 */
      const UINT32 code   = alone ? 2 : 1 + rnd() % (words < 4 ? words : 4);
      const UINT32 before = alone || rnd() % 3 ? rnd() % (words - code + 1) : 0;
      const UINT32 after  = words - code - before;
      const UINT32 r      = 32 - words;
      const UINT32 from   = 0x180000 + i * 0x100;
      const bool jump     = alone || before;
      UINT32 at           = p + 9 + jump;
      UINT32 next;

      if (alone)
         at = ((at + 15) & ~15u) + (rnd() % 2 ? 15 - rnd() % 4 : rnd() % 16);
      next = alone ? (at + words + 15) & ~15u : at + words;
      p         = load_address(p, 10, from);
      ram[p++]  = 32u << 26 | 9u << 21 | 10u << 16 | 0xFC;                   /* lwz r9, 0xfc(r10) */
      ram[p++]  = 26u << 26 | 9u << 21 | 9u << 16 | 0x80;                    /* xori r9, r9, 0x80 */
      ram[p++]  = 36u << 26 | 9u << 21 | 10u << 16 | 0xFC;                   /* stw r9, 0xfc(r10) */
      ram[p++]  = 31u << 26 | 10u << 21 | 10u << 16 | 9u << 11 | 266 << 1;   /* add r10, r10, r9 */
      ram[p++]  = 46u << 26 | r << 21 | 10u << 16;                           /* lmw */
      ram[p++]  = 15u << 26 | 10u << 21 | ((at * 4) >> 16);                  /* lis r10 */
      ram[p++]  = 47u << 26 | r << 21 | 10u << 16 | ((at * 4) & 0xFFFF);     /* stmw */
      ram[(from + 0xFC) / 4] = 0;
      if (jump)
         ram[p]   = 18u << 26 | (at + before - p) * 4;                       /* to the code */
      p = at;
      for (k = 0; k < 2; k++)
      {
         for (n = 0; n < words; n++)
         {
            UINT32 word = rnd();
            if (n >= before && n < before + code)
               word = 14u << 26 | 8u << 21 | 8u << 16 | (rnd() & 0x7FFF);    /* addi r8, r8 */
            if (n == before + code - 1 && (alone || after))
               word = 18u << 26 | (next - at - n) * 4;                       /* past the data */
            ram[from / 4 + 0x20 * k + n] = word;
            if (!k)
               ram[p + n] = word;
         }
      }
      p = next;
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
}

/* A loop of loops that wait: for a word that interrupts count up, for the decrementer or for a
 * register to run out. Some only look like it, as they count something or read what is not RAM. */
static void make_waits(UINT32 p)
{
   static const UINT32 count_up[] = {
      0x83e02f00, 0x3bff0001, 0x93e02f00, 0x4c000064            /* lwz r31; addi r31, 1; stw r31; rfi */
   };
   /* What the loops with calls call */
   static const UINT32 called[8][4] = {
      { 0x4e800020 },                                           /* blr */
      { 0x4e800020 },
      { 0x54a5103a, 0x4e800020 },                               /* rlwinm r5, r5, 2, 0, 29; blr */
      { 0x80a02f04, 0x7ca50774, 0x2f850000, 0x4e800020 },       /* lwz r5; extsb r5, r5; cmpwi cr7; blr */
      { 0x38e70001, 0x4e800020 },                               /* addi r7, r7, 1; blr */
      { 0x90e02f08, 0x4e800020 },                               /* stw r7, 0x2f08(0); blr */
      { 0x80ab0000, 0x4e800020 },                               /* lwz r5, 0(r11), not RAM; blr */
      { 0x80a02f08, 0x38a50001, 0x90a02f08, 0x4e800020 }        /* counts in the RAM */
   };
   const UINT32 first = p;
   UINT32 i, n, start;

   memcpy(&ram[0x2e00 / 4], called, sizeof(called));
   for (i = 0; i < 8; i++)
      ram[0x2f20 / 4 + i] = 0x2e00 + 16 * i;
   ram[0x2f04 / 4] = rnd();
   ram[0x2f08 / 4] = 0;
   memcpy(&ram[0x500 / 4], count_up, sizeof(count_up));
   memcpy(&ram[0x900 / 4], count_up, sizeof(count_up));
   ram[0x90C / 4] = 0x3bc00000 | (100 + rnd() % 2000);          /* li r30; mtdec r30; rfi */
   ram[0x910 / 4] = 0x7fd603a6;
   ram[0x914 / 4] = 0x4c000064;
   ram[0x2f00 / 4] = 0;
   ram[p++] = 0x3bc00100;                                       /* li r30, 256 */
   ram[p++] = 0x7fd603a6;                                       /* mtdec r30 */

   for (i = 0; i < 64; i++)
   {
      const UINT32 kind = rnd() % 14;

      if (rnd() % 4 == 0)
         ram[p++] = 14u << 26 | 7u << 21 | 7u << 16 | 1;        /* addi r7, r7, 1 */
      if (kind < 6)
      {
         ram[p++] = 0x80802f00;                                 /* lwz r4, 0x2f00(0) */
         ram[p++] = 0x39402f00 | (rnd() % 2 ? 0 : 0x80);        /* li r10 */
         ram[p++] = 0x3d60f000;                                 /* lis r11, 0xf000 */
         start    = p;
         switch (kind)
         {
            case 0:
               ram[p++] = 0x80602f00;                           /* lwz r3, 0x2f00(0) */
               break;
            case 1:
               ram[p++] = 0x3d200000;                           /* lis r9, 0 */
               ram[p++] = 0x81292f00;                           /* lwz r9, 0x2f00(r9) */
               ram[p++] = 0x55230000 | 0x3E;                    /* rlwinm r3, r9, 0, 0, 31 */
               break;
            case 2:                                             /* counts the turns */
               ram[p++] = 0x38e70001;
               ram[p++] = 0x80602f00;
               break;
            case 3:                                             /* what is not RAM */
               ram[p++] = 0x808b0000 | 5u << 21;                /* lwz r5, 0(r11) */
               ram[p++] = 0x80602f00;
               break;
            case 4:                                             /* looks before it reads */
               ram[p++] = 0x7c032000;                           /* cmpw r3, r4 */
               ram[p++] = 0x80602f00;
               ram[p++] = 0x41820000 | ((start - p) * 4 & 0xFFFC);
               continue;
            default:                                            /* an address that it has read */
               ram[p++] = 0x818a0000;                           /* lwz r12, 0(r10) */
               ram[p++] = 0x558c04be;                           /* rlwinm r12, r12, 0, 18, 31 */
               ram[p++] = 0x80ac0000;                           /* lwz r5, 0(r12) */
               ram[p++] = 0x80602f00;
               break;
         }
         ram[p++] = rnd() % 2 ? 0x7c032000 : 0x7c032040;        /* cmpw, cmplw r3, r4 */
         ram[p++] = 0x41820000 | ((start - p) * 4 & 0xFFFC);    /* beq */
      }
      else if (kind >= 11)                                      /* loops of several blocks */
      {
         ram[p++] = 0x80802f00;                                 /* lwz r4, 0x2f00(0) */
         ram[p++] = 0x3d60f000;                                 /* lis r11, 0xf000 */
         start    = p;
         n        = rnd() % 3 ? rnd() % 4 : rnd() % 8;
         if (kind == 11)                                        /* a call by what is in the RAM */
         {
            ram[p++] = 0x80002f20 + 4 * n;                      /* lwz r0; mtlr r0; blrl */
            ram[p++] = 0x7c0803a6;
            ram[p++] = 0x4e800021;
         }
         else if (kind == 12)                                   /* a call */
         {
            ram[p] = 18u << 26 | ((0x2e00 + 16 * n - 4 * p) & 0x3fffffc) | 1;
            p++;
         }
         if (rnd() % 2)                                         /* two ways back */
         {
            ram[p++] = 0x88a02f05;                              /* lbz r5, 0x2f05(0) */
            ram[p++] = 0x7ca50774;                              /* extsb r5, r5 */
            ram[p++] = 0x2c850000 | (rnd() % 2 ? 0 : 0xFF80);   /* cmpwi cr1, r5 */
            ram[p++] = 0x41840008;                              /* blt cr1, over the next */
            ram[p++] = 0x60000000;
         }
         ram[p++] = 0x80602f00;                                 /* lwz r3, 0x2f00(0) */
         ram[p++] = 0x7c032000;                                 /* cmpw r3, r4 */
         if (rnd() % 2)
         {
            ram[p++] = 0x40820008;                              /* bne, over the next */
            ram[p] = 18u << 26 | ((start - p) * 4 & 0x3fffffc); /* b */
            p++;
         }
         else
         {
            ram[p++] = 0x41820000 | ((start - p) * 4 & 0xFFFC);
         }
      }
      else if (kind < 8)
      {
         n = rnd() % 4;
         if (n == 0)
         {
            ram[p++] = 0x3bc0ff00 | (rnd() & 0xFF);             /* li r30, below 0 */
            ram[p++] = 0x7fd603a6;                              /* mtdec r30 */
         }
         ram[p++] = 0x38c00000 | (rnd() % 600);                 /* li r6 */
         start    = p;
         ram[p++] = 0x7c7602a6;                                 /* mfdec r3 */
         ram[p++] = n < 2 ? 0x2c030000 : (n == 2 ? 0x7c033000 : 0x2c030000 | (rnd() % 500));
         ram[p++] = (n < 2 ? 0x41800000 : 0x41810000) | ((start - p) * 4 & 0xFFFC);     /* blt, bgt */
      }
      else
      {
         ram[p++] = 0x38600000 | (rnd() % 3 ? rnd() % 700 : rnd() % 4);                 /* li r3 */
         if (kind == 8)
         {
            ram[p++] = 0x7c6903a6;                              /* mtctr r3 */
            start    = p;
            ram[p++] = 0x42000000;                              /* bdnz */
            if (!(ram[p - 3] & 0xFFFF))                         /* 0 is 2^32 turns */
               ram[p - 3] |= 1;
         }
         else
         {
            if (!(ram[p - 1] & 0xFFFF))
               ram[p - 1] |= 1;
            start    = p;
            ram[p++] = 0x3463ffff;                              /* addic. r3, r3, -1 */
            if (kind == 10)
               ram[p++] = 0x38e70001;
            ram[p++] = 0x40820000 | ((start - p) * 4 & 0xFFFC); /* bne */
         }
      }
   }
   ram[p] = 18u << 26 | (((first - p) * 4) & 0x3fffffc);
}

/* The instruction with the first eight registers in place of the others, so that what is in
 * them gets used again soon */
static UINT32 few_registers(UINT32 op)
{
   const UINT32 code = op >> 26;
   const UINT32 sub  = (op >> 1) & 0x3FF;

   if (code == 31 && sub != 467 && sub != 339)
      return op & ~0x03180000u & ~0x0000C000u;
   if (code == 59 || (code == 63 && sub != 70 && sub != 38 && sub != 711 && sub != 134))
      return op & ~0x03180000u & ~0x0000C000u & ~((sub & 31) >= 23 ? 0x00000600u : 0);
   if (code == 7 || code == 8 || (code >= 12 && code <= 15) || (code >= 20 && code <= 55))
      return op & ~0x03180000u;
   return op;
}

/* kind: 0 a random program, 1 one random instruction, 2 a loop over memory, 3 calls,
 * 4 one that changes itself, 5 one that looks at FPSCR, 6 one that saves registers,
 * 7 one that loads itself, 8 one that waits */
static void make_program(UINT32 seed, int kind, int fp)
{
   static const UINT32 loop[] = {
      0x3c600010, 0x38800000, 0x38a04000, 0x7ca903a6, 0x7cc3202e, 0x7ce73214, 0x54e7283e,
      0x7ce72278, 0x7ce3212e, 0x38840004, 0x2c070000, 0x41820008, 0x39080001, 0x4200ffdc,
      0x4bffffcc
   };
   UINT32 i, v, p, first, count = kind == 1 ? 1 : 2048;
   int r;

   rs_hi = mix(seed + 1);
   rs_lo = seed;
   bus_hash  = 0;
   bus_count = 0;

   for (i = 0; i < 0x200000; i++)
      ram[i] = mix(seed * 0x9E3779B1u + i);
   for (i = 0; i < 0x4000; i++)
      ram[i] = 18u << 26 | 0x3000 | 2;              /* around the program: ba 0x3000 */
   for (v = 0x100; v < 0x1800; v += 0x100)         /* the vectors: a few nops and rfi */
   {
      for (i = 0; i < 4; i++)
         ram[v / 4 + i] = 0x60000000;
      ram[v / 4 + 4] = 19u << 26 | 50 << 1;
   }
   ram[0x100 / 4]   = 18u << 26 | 0x3000 | 2;       /* reset: ba 0x3000 */

   p = 0x3000 / 4;
   for (r = 0; r < 32; r++)                        /* registers: addresses and numbers */
   {
      v = rnd();
      switch (r % 4)
      {
         case 0: v = 0x100000 + (v & 0x3ffffc); break;
         case 1: v = (UINT32)((int)(v % 512) - 256); break;
         case 2: v = 0x700000 + (v & 0x1fffff); break;
         default:
            if (v & 1)    /* the values instructions have special cases for */
            {
               static const UINT32 edge[] = { 0, 1, 0xffffffff, 0x80000000, 0x7fffffff, 31, 32, 33 };
               v = edge[(v >> 1) & 7];
            }
            break;
      }
      ram[p++] = 15u << 26 | (UINT32)r << 21 | v >> 16;
      ram[p++] = 24u << 26 | (UINT32)r << 21 | (UINT32)r << 16 | (v & 0xffff);
   }
   if (fp)
   {
      for (r = 0; r < 32; r++)
      {
         float x = (float)((int)(rnd() % 20000) - 10000) / (float)(1 + rnd() % 97);
         memcpy(&ram[0x2000 / 4 + r], &x, 4);
         ram[p++] = 48u << 26 | (UINT32)r << 21 | (UINT32)(0x2000 + r * 4);   /* lfs */
      }
      for (r = 0; r < 32; r++)                     /* and for some the special ones */
      {
         static const UINT32 special[][2] = {
            { 0, 0 }, { 0x80000000, 0 }, { 0x7ff00000, 0 }, { 0xfff00000, 0 },   /* zeros, infinities */
            { 0x7ff80000, 0 }, { 0x7ff00000, 1 }, { 0xfff40000, 0x55 },          /* NaNs */
            { 0, 1 }, { 0x800fffff, 0xffffffff }, { 0x00100000, 0 },              /* around the smallest */
            { 0x7fefffff, 0xffffffff }, { 0x47efffff, 0xf0000000 },               /* the largest, as double and single */
            { 0x36a00000, 0 }, { 0x3ff00000, 0 }, { 0x41e00000, 0 }, { 0xc1e00000, 0x00200000 }
         };
         const UINT32 pick = rnd();
         if (pick % 4)
            continue;
         ram[0x2100 / 4 + 2 * r]     = special[(pick >> 8) % 16][0];
         ram[0x2100 / 4 + 2 * r + 1] = special[(pick >> 8) % 16][1];
         ram[p++] = 50u << 26 | (UINT32)r << 21 | (UINT32)(0x2100 + r * 8);   /* lfd */
      }
   }
   ram[p++] = 15u << 26;                           /* lis r0, 0 */
   ram[p++] = 24u << 26 | 0xb000;                  /* ori r0, r0, EE | FP | ME */
   ram[p++] = 31u << 26 | 146 << 1;                /* mtmsr r0 */
   if (fp && seed % 5 < 2)                         /* another way to round, for now */
      ram[p++] = 63u << 26 | 7 << 23 | (1 + rnd() % 3) << 12 | 134 << 1;     /* mtfsfi */
   first    = p;
   if (kind == 2)
   {
      memcpy(&ram[0x3000 / 4], loop, sizeof(loop));
      return;
   }
   if (kind == 3)
   {
      make_calls(p);
      return;
   }
   if (kind == 4)
   {
      make_patches(p);
      return;
   }
   if (kind == 5)
   {
      make_looks(p);
      return;
   }
   if (kind == 6)
   {
      make_saves(p);
      return;
   }
   if (kind == 7)
   {
      make_loads(p);
      return;
   }
   if (kind == 8)
   {
      make_waits(p);
      return;
   }
   for (i = 0; i < count; i++)
      ram[p++] = seed % 2 ? few_registers(instruction(fp)) : instruction(fp);
   /* Around again, or for the single instruction: stay */
   ram[p] = 18u << 26 | ((kind == 1 ? 0 : (first - p) * 4) & 0x3fffffc);
}

typedef struct
{
   int    executed;
   UINT32 pc, state, ram, bus_hash, bus_count;
} result_t;

static void run(UINT32 seed, int kind, int fp, bool jit, result_t *results, int slices)
{
   int k, executed = 0;
   make_program(seed, kind, fp);
   ppc_set_jit_enabled(jit);
   {
      /* What a reset leaves as it was is not to come from the run before */
      blockfile_t file;
      blockfile_open_read(&file, fresh, sizeof(fresh));
      ppc_load_state(&file);
   }
   ppc_reset();
   for (k = 0; k < slices; k++)
   {
      result_t *r = &results[k];
      int cycles   = ppc_execute((int)(rnd() % (kind == 1 ? 40 : 3000)) + 1);
      executed    += cycles;
      if (!cycles)                  /* it stopped at something invalid: from the start again */
         ppc_reset();
      if (rnd() % 6 == 0)           /* an interrupt, which is there for a few cycles */
      {
         ppc_set_irq_line(1);
         executed += ppc_execute((int)(rnd() % 4) + 1);
         ppc_set_irq_line(0);
      }
      r->executed  = executed;
      r->pc        = ppc_get_pc();
      r->state     = state_hash();
      r->ram       = (k % 8 == 7 || k == slices - 1) ? hash_words(ram, RAM_SIZE, 2) : 0;
      r->bus_hash  = bus_hash;
      r->bus_count = bus_count;
   }
}

/* An interrupt that waits for the program to enable it does so in a state as well, and so
 * does one that came in the meantime not */
static bool test_pending_interrupt(void)
{
   blockfile_t file;
   unsigned i;
   bool taken[2];

   memset(ram, 0, 0x1000);
   for (i = 0x100 / 4; i < 0x300 / 4; i++)
      ram[i]          = 0x60000000;     /* nop */
   ram[0x300 / 4]     = 0x60038000;     /* ori r3,r0,0x8000 */
   ram[0x304 / 4]     = 0x7C600124;     /* mtmsr r3: external interrupts on */
   ram[0x308 / 4]     = 0x48000000;     /* b . */
   ram[0x500 / 4]     = 0x48000000;     /* the interrupt's vector */
   for (i = 0; i < 2; i++)
   {
      blockfile_open_read(&file, fresh, sizeof(fresh));
      ppc_load_state(&file);
      ppc_reset();
      ppc_set_irq_line(i == 0);
      ppc_execute(10);
      save_state(state);
      ppc_set_irq_line(i != 0);
      ppc_execute(10);
      blockfile_open_read(&file, state, sizeof(state));
      ppc_load_state(&file);
      ppc_execute(1000);
      taken[i] = ppc_get_pc() == 0x500;
   }
   ppc_set_irq_line(0);
   printf("pending interrupts: %s\n", taken[0] && !taken[1] ? "ok" : "FAILED");
   return taken[0] && !taken[1];
}

#ifdef PPC_JIT
/* Variables next to code are written with no harm to it, and code is only forgotten if it is written
 * itself. A few instructions at 2008h that ran once tell. */
static bool keeps_blocks_with(UINT32 store, UINT32 address, UINT32 size)
{
   blockfile_t file;

   memset(ram, 0, 0x3000);
   ram[0x100 / 4]     = 0x4800210A;     /* ba 0x2108: out of the mirror it starts in */
   ram[0x2108 / 4]    = 0x38600001;     /* li r3,1 */
   ram[0x210C / 4]    = 0x38800200;     /* li r4,0x200 */
   ram[0x2110 / 4]    = 0x4BFFE0F0;     /* b 0x200 */
   ram[0x200 / 4]     = 0x38630001;     /* addi r3,r3,1 */
   ram[0x204 / 4]     = 0x90640010;     /* stw r3,16(r4) */
   ram[0x208 / 4]     = store;
   ram[0x20C / 4]     = 0x4BFFFFF4;     /* b 0x200, with the variables after it */
   blockfile_open_read(&file, fresh, sizeof(fresh));
   ppc_load_state(&file);
   ppc_reset();
   ppc_execute(2000);
   if (size)
      ppc_memory_written(address, size);
   return ppc_get_state()->jit_code_lines[0x2108 >> JIT_LINE_SHIFT] != 0 && ram[0x210 / 4] > 400;
}

static bool keeps_blocks(UINT32 address, UINT32 size)
{
   return keeps_blocks_with(0xD8240018, address, size);         /* stfd f1,24(r4) */
}

static bool test_variables(void)
{
   bool ok;

   ppc_set_jit_enabled(true);
   ok = keeps_blocks(0, 0) && keeps_blocks(0x2100, 8) && keeps_blocks(0x2114, 0x700) && keeps_blocks(0x2107, 1)
      && keeps_blocks(0x210, 4) && keeps_blocks(0x7FFFFC, 64) && keeps_blocks(0xFFF02108, 4)
      && !keeps_blocks(0x2107, 2) && !keeps_blocks(0x2104, 8) && !keeps_blocks(0x2113, 1) && !keeps_blocks(0x1000, 0x2000)
      && !keeps_blocks(0x20C, 1) && !keeps_blocks(0x20D4, 0x60) && !keeps_blocks(0x210C, 0xFFFFFFFF)
      && keeps_blocks_with(0xD8241F00, 0, 0) && !keeps_blocks_with(0xD8241F04, 0, 0);     /* stfd to 0x2100, 0x2104 */
   printf("variables next to code: %s\n", ok ? "ok" : "FAILED");
   return ok;
}
#endif

int main(int argc, char **argv)
{
   static result_t a[MAX_SLICES], b[MAX_SLICES];
   static const struct { int kind, fp, slices, share; const char *name; } sets[] = {
      { 0, 0, 32,  1, "programs" },
      { 0, 1, 32,  1, "programs with floating point" },
      { 1, 0, 4,  40, "single instructions" },
      { 1, 1, 4,  40, "single instructions with floating point" },
      { 2, 0, 64,  0, "loop" },
      { 3, 0, 64, 10, "calls" },
      { 4, 0, 64, 10, "programs that change themselves" },
      { 5, 1, 32,  4, "programs that look at FPSCR" },
      { 6, 0, 32,  4, "programs that save registers" },
      { 7, 0, 64,  4, "programs that load themselves" },
      { 8, 0, 64,  8, "programs that wait" }
   };
   PPC_FETCH_REGION fetch[3];
   PPC_CONFIG config;
   bus_t bus;
   UINT32 seeds = argc > 1 ? (UINT32)strtoul(argv[1], NULL, 0) : 10;
   UINT32 first = argc > 2 ? (UINT32)strtoul(argv[2], NULL, 0) : 0;
   unsigned set, failures = 0;

   ram = (UINT32 *)calloc(1, RAM_SIZE + 64);
   if (!ram)
      return 1;

   bus_init(&bus, NULL);
   bus.read8   = read8;
   bus.read16  = read16;
   bus.read32  = read32;
   bus.read64  = read64;
   bus.write8  = write8;
   bus.write16 = write16;
   bus.write32 = write32;
   bus.write64 = write64;

   memset(&config, 0, sizeof(config));
   config.pvr                      = PPC_MODEL_603R;
   config.bus_frequency            = BUS_FREQUENCY_66MHZ;
   config.bus_frequency_multiplier = 0x25;
   ppc_attach_bus(&bus);
   ppc_set_ram_ptr((UINT8 *)ram);
   ppc_init(&config);

   memset(fetch, 0, sizeof(fetch));
   fetch[0].start = 0;
   fetch[0].end   = RAM_SIZE - 1;
   fetch[0].ptr   = ram;
   fetch[1].start = 0xfff00000;
   fetch[1].end   = 0xffffffff;
   fetch[1].ptr   = ram;
   ppc_set_fetch(fetch);
   ppc_reset();
   save_state(fresh);
   failures += !test_pending_interrupt();

   for (set = 0; set < sizeof(sets) / sizeof(sets[0]); set++)
   {
      UINT32 count = sets[set].share ? seeds * (UINT32)sets[set].share : 1;
      UINT32 seed;
      unsigned bad = 0;
      for (seed = first; seed < first + count; seed++)
      {
         int k;
         run(seed, sets[set].kind, sets[set].fp, false, a, sets[set].slices);
         run(seed, sets[set].kind, sets[set].fp, true,  b, sets[set].slices);
         for (k = 0; k < sets[set].slices; k++)
         {
            if (!memcmp(&a[k], &b[k], sizeof(a[k])))
               continue;
            if (bad++ < 5)
               printf("  seed %u slice %d: cycles %d/%d pc %08x/%08x state %s memory %s bus %u/%u\n",
                     (unsigned)seed, k, a[k].executed, b[k].executed,
                     (unsigned)a[k].pc, (unsigned)b[k].pc,
                     a[k].state == b[k].state ? "same" : "differs",
                     a[k].ram == b[k].ram ? "same" : "differs",
                     (unsigned)a[k].bus_count, (unsigned)b[k].bus_count);
            break;
         }
      }
      printf("%s: %u of %u differ\n", sets[set].name, bad, (unsigned)count);
      failures += bad;
   }
#ifdef PPC_JIT
   if (!jit_init())
   {
      printf("the recompiler does not start\n");
      failures++;
   }
   else
      failures += !test_variables();
#endif
#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64)) && defined(PPC_JIT)
   printf("stack walks: %u, of which %u got lost\n", walks, walks_lost);
   failures += !walks || walks_lost;
#endif
#ifndef PPC_JIT
   printf("(no recompiler in this build: the interpreter against itself)\n");
#endif
   free(ram);
   if (failures)
   {
      printf("FAILED\n");
      return 1;
   }
   printf("ppc_jit_test: ok\n");
   return 0;
}
