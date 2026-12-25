/* Runs random PowerPC programs by the interpreter and by the recompiler, and
 * compares the registers and the memory they leave. Each is run, changed in
 * places and run again, so code goes where other code was.
 *
 * With __SWITCH2__ the code cache is the Switch 2's, on a system of the test's
 * own where only what was published is there to be run. See run.sh. */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#ifdef __SWITCH2__
#include <switch.h>
#endif

#include "BlockFile.h"
#include "CPU/Bus.h"
#include "CPU/PowerPC/ppc.h"

#define RAM_BYTES  0x800000u
#define CODE       0x1000u
#define CODE_WORDS 400u
#define DATA       0x100000u
#define DATA_WORDS 256u

static uint32_t ram[RAM_BYTES / 4], rom[0x4000], program[CODE_WORDS + 8];
static uint32_t seed = 1;
static unsigned body;          /* where what may change begins */

/* --- the machine --- */

static UINT8  read8(void *o, UINT32 a)  { (void)o; return a < RAM_BYTES ? ((uint8_t *)ram)[a ^ 3] : 0xff; }
static UINT16 read16(void *o, UINT32 a) { (void)o; return a < RAM_BYTES ? *(uint16_t *)((uint8_t *)ram + (a ^ 2)) : 0xffff; }
static UINT32 read32(void *o, UINT32 a) { (void)o; return a < RAM_BYTES ? ram[a / 4] : ~0u; }
static void write8(void *o, UINT32 a, UINT8 d)   { (void)o; if (a < RAM_BYTES) ((uint8_t *)ram)[a ^ 3] = d; }
static void write16(void *o, UINT32 a, UINT16 d) { (void)o; if (a < RAM_BYTES) *(uint16_t *)((uint8_t *)ram + (a ^ 2)) = d; }
static void write32(void *o, UINT32 a, UINT32 d) { (void)o; if (a < RAM_BYTES) ram[a / 4] = d; }

void DebugLog(const char *fmt, ...) { (void)fmt; }
void InfoLog(const char *fmt, ...)  { (void)fmt; }
bool ErrorLog(const char *fmt, ...)
{
   va_list va;
   va_start(va, fmt);
   vprintf(fmt, va);
   va_end(va);
   printf("\n");
   exit(1);
}

/* --- the Switch 2's side --- */

#ifdef __SWITCH2__
static size_t published;
static unsigned unpublished;

Result jitCreate(Jit *jit, size_t size)
{
   jit->type     = JitType_SetProcessMemoryPermission;
   jit->size     = size;
   jit->rx_addr  = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   jit->src_addr = malloc(16);
   jit->rw_addr  = calloc(1, size);
   return jit->rx_addr == MAP_FAILED;
}

Result jitClose(Jit *jit)
{
   /* A branch that was sent straight on, but not published, still works */
   if (memcmp(jit->rx_addr, jit->rw_addr, jit->size))
   {
      printf("FAIL: code was written and not published\n");
      unpublished++;
   }
   munmap(jit->rx_addr, jit->size);
   free(jit->src_addr);
   free(jit->rw_addr);
   return 0;
}

Result kaihenPublishJitAlias(Jit *jit, size_t offset, const void *bytes, size_t size)
{
   memcpy((char *)jit->rx_addr + offset, bytes, size);
   published += size;
   return 0;
}

void armDCacheFlush(void *at, size_t size) { (void)at; (void)size; }
void armICacheInvalidate(void *at, size_t size) { __builtin___clear_cache((char *)at, (char *)at + size); }
#endif

/* --- the programs --- */

static uint32_t rnd(uint32_t n)
{
   seed = seed * 1103515245u + 12345u;
   return (seed >> 12) % n;
}

/* r3 to r12 are the program's to use, r13 is where its data is */
static uint32_t reg(void) { return 3 + rnd(10); }

static uint32_t x31(uint32_t d, uint32_t a, uint32_t b, uint32_t xo)
{
   return 31u << 26 | d << 21 | a << 16 | b << 11 | xo << 1 | rnd(2);
}

static uint32_t instruction(void)
{
   static const unsigned arithmetic[] = { 266, 10, 138, 40, 8, 136, 235, 75, 11, 104, 202, 200 };
   static const unsigned logic[]      = { 28, 60, 444, 412, 316, 476, 124, 284, 24, 536, 792 };
   static const unsigned one[]        = { 26, 922, 954 };
   static const unsigned op_imm[]     = { 14, 15, 12, 13, 8, 7, 24, 25, 26, 27, 28, 29 };
   static const unsigned memory[]     = { 32, 36, 34, 38, 40, 44, 42 };
   const uint32_t d = reg(), a = reg(), b = reg();
   unsigned op;
   switch (rnd(9))
   {
      case 0:
      case 1:
         op = arithmetic[rnd(12)];
         return x31(d, a, op == 104 || op == 202 || op == 200 ? 0 : b, op);
      case 2:
         return x31(d, a, b, logic[rnd(11)]);
      case 3:
         return x31(d, a, 0, one[rnd(3)]);
      case 4:
         return x31(d, a, rnd(32), 824);                       /* srawi */
      case 5:
         return op_imm[rnd(12)] << 26 | d << 21 | a << 16 | rnd(0x10000);
      case 6:
         return (rnd(2) ? 21u : 20u) << 26 | d << 21 | a << 16 | rnd(32) << 11 | rnd(32) << 6 | rnd(32) << 1 | rnd(2);
      case 7:
         if (rnd(2))                                           /* cmpi, cmpli */
            return (rnd(2) ? 11u : 10u) << 26 | rnd(8) << 23 | a << 16 | rnd(0x10000);
         return 31u << 26 | rnd(8) << 23 | a << 16 | b << 11 | (rnd(2) ? 0u : 32u) << 1;
      default:
         op = memory[rnd(7)];
         return (uint32_t)op << 26 | d << 21 | 13u << 16 | rnd(DATA_WORDS) * 4u;
   }
}

static void program_make(void)
{
   unsigned i = 0, r;
   for (r = 3; r <= 12; r++)
   {
      program[i++] = 15u << 26 | r << 21 | rnd(0x10000);               /* lis */
      program[i++] = 24u << 26 | r << 21 | r << 16 | rnd(0x10000);     /* ori */
   }
   program[i++] = 15u << 26 | 13u << 21 | DATA >> 16;
   program[i++] = 14u << 26 | 14u << 21;                               /* li r14, 0 */
   program[i++] = 31u << 26 | 14u << 21 | 1u << 16 | 467u << 1;        /* mtxer r14 */
   program[i++] = 31u << 26 | 14u << 21 | 0xffu << 12 | 144u << 1;     /* mtcr r14 */
   program[i++] = 14u << 26 | 14u << 21 | (1 + rnd(40));               /* li r14 */
   program[i++] = 31u << 26 | 14u << 21 | 9u << 16 | 467u << 1;        /* mtctr r14 */
   body = r = i;
   while (i < CODE_WORDS)
   {
      /* now and then over the next few, as a condition has it */
      if (!rnd(6))
         program[i++] = 16u << 26 | (rnd(2) ? 12u : 4u) << 21 | rnd(32) << 16 | (1 + rnd(5)) * 4u;
      else
         program[i++] = instruction();
   }
   for (; i < CODE_WORDS + 5; i++)
      program[i] = 24u << 26;                                          /* nop, for the branches */
   program[i] = 16u << 26 | 16u << 21 | ((r - i) * 4u & 0xfffc);       /* bdnz */
   i++;
   program[i] = 18u << 26;                                             /* b . */
}

static void program_change(void)
{
   unsigned n = 1 + rnd(30);
   while (n--)
   {
      const unsigned at = body + rnd(CODE_WORDS - body);
      if (program[at] >> 26 != 16)
         program[at] = instruction();
   }
}

typedef struct result
{
   uint32_t r[32], cr, ctr, xer, data[DATA_WORDS];
} result_t;

PPC_REGS *ppc_get_state(void);

static void run(result_t *out, bool recompiler)
{
   const PPC_REGS *regs = ppc_get_state();
   unsigned i;
   memset(out, 0, sizeof(*out));
   ppc_set_jit_enabled(recompiler);
   memcpy(ram + CODE / 4, program, sizeof(program));
   for (i = 0; i < DATA_WORDS; i++)
      ram[DATA / 4 + i] = i * 0x9e3779b9u;
   ppc_reset();
   ppc_execute(200000);
   for (i = 3; i < 15; i++)
      out->r[i] = regs->r[i];
   for (i = 0; i < 8; i++)
      out->cr = out->cr << 4 | (regs->cr[i] & 15u);
   out->ctr = regs->ctr;
   memcpy(out->data, ram + DATA / 4, sizeof(out->data));
}

int main(int argc, char **argv)
{
   static PPC_FETCH_REGION fetch[3];
   static result_t want, have;
   static const PPC_CONFIG config = { PPC_MODEL_603R, 0x10, BUS_FREQUENCY_66MHZ };
   const unsigned count = argc > 1 ? (unsigned)atoi(argv[1]) : 100;
   unsigned n, k, wrong = 0;
   bus_t bus;

   bus_init(&bus, NULL);
   bus.read8   = read8;
   bus.read16  = read16;
   bus.read32  = read32;
   bus.write8  = write8;
   bus.write16 = write16;
   bus.write32 = write32;
   fetch[0].start = 0;
   fetch[0].end   = RAM_BYTES - 1;
   fetch[0].ptr   = ram;
   fetch[1].start = 0xfff00000u;
   fetch[1].end   = 0xfff0ffffu;
   fetch[1].ptr   = rom;
   rom[0x100 / 4] = 18u << 26 | CODE | 2;                              /* ba */

   ppc_attach_bus(&bus);
   ppc_set_ram_ptr((UINT8 *)ram);
   ppc_init(&config);
   ppc_set_fetch(fetch);
   for (n = 0; n < count; n++)
   {
      program_make();
      for (k = 0; k < 3; k++)
      {
         run(&want, false);
         run(&have, true);
         if (memcmp(&want, &have, sizeof(want)))
         {
            if (wrong++ < 5)
               printf("FAIL: program %u, change %u: not what the interpreter leaves\n", n, k);
         }
         program_change();
      }
      if (n % 50 == 49)
         ppc_shutdown();
   }
   ppc_shutdown();
#ifdef __SWITCH2__
   wrong += unpublished;
   if (!published)
   {
      printf("FAIL: no code was published: the recompiler did not run\n");
      wrong++;
   }
#endif
   printf("jittest: %u programs, three times each, %u unlike the interpreter's\n", count, wrong);
   return wrong != 0;
}
