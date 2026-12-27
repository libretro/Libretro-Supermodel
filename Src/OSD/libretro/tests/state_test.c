/* Regression test for the save states around the machine: one that is cut off,
 * damaged, of another game or not laid out right is refused before anything is
 * changed, those from before blocks were added are not, and what the core has
 * of its own goes into them.
 *
 *   make state_test && ./state_test
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "CPU/PowerPC/ppc.h"
#include "Network/net_board.h"
#include "OSD/Logger.h"
#include "../libretroSession.h"
#include "../libretroState.h"
#include "../libretro_cbs.h"

static unsigned failures;

#define CHECK(x) do { if (!(x)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #x); failures++; } } while (0)

void InfoLog(const char *format, ...)               { (void)format; }
enum Result ErrorLog(const char *format, ...)       { (void)format; return FAIL; }
void DebugLogMessage(const char *format, ...)       { (void)format; }
static void quiet(enum retro_log_level level, const char *format, ...) { (void)level; (void)format; }
retro_log_printf_t log_cb = quiet;

session_t session;
static game_t game;
static machine_t machine;
static inputs_t inputs;
static UINT8 memory[200], other[4];
static unsigned loads;
static bool with_new;                  /* blocks that older states do not have */

/* A machine with one block that has always been there, one of a size that is not what it was
 * and one that was added */
void machine_wait(machine_t *m) { (void)m; }

void machine_save_state(machine_t *m, blockfile_t *file)
{
   (void)m;
   blockfile_new_block(file, "Model 3", "");
   blockfile_write(file, memory, sizeof(memory));
   blockfile_new_block(file, "DriveBoard.2", "");
   blockfile_write(file, other, with_new ? sizeof(other) : 1);
   if (with_new)
   {
      blockfile_new_block(file, PPC_INTERRUPT_BLOCK, "");
      blockfile_write(file, other, sizeof(other));
   }
}

void machine_load_state(machine_t *m, blockfile_t *file)
{
   (void)m;
   loads++;
   CHECK(blockfile_find_block(file, "Model 3") && blockfile_read(file, memory, sizeof(memory)));
}

void inputs_save_state(const inputs_t *in, blockfile_t *file)
{
   blockfile_new_block(file, INPUTS_STATE_BLOCK, "");
   blockfile_write(file, &in->num_terms, 4);
}

void inputs_load_state(inputs_t *in, blockfile_t *file)
{
   if (blockfile_find_block(file, INPUTS_STATE_BLOCK))
      blockfile_read(file, &in->num_terms, 4);
}

/* The one file there is */
static UINT8 *stored;
static int64_t stored_size;

bool filestream_write_file(const char *path, const void *data, int64_t size)
{
   (void)path;
   free(stored);
   stored      = (UINT8 *)malloc((size_t)size);
   stored_size = size;
   memcpy(stored, data, (size_t)size);
   return true;
}

int64_t filestream_read_file(const char *path, void **data, int64_t *size)
{
   (void)path;
   *data = malloc((size_t)stored_size + 1);
   *size = stored_size;
   memcpy(*data, stored, (size_t)stored_size);
   return 1;
}

static void fill(UINT8 value) { memset(memory, value, sizeof(memory)); }

static bool refuses(const UINT8 *data, size_t size)
{
   const unsigned before = loads;
   return !state_load(&machine, data, size) && loads == before;
}

int main(void)
{
   static UINT8 data[4096], again[4096], copy[4096];
   size_t size, old_size, i;
   unsigned bit, accepted = 0;

   machine.game       = &game;
   session.machine    = &machine;
   session.inputs     = &inputs;
   session.frame_rate = FRAME_RATE_NATIVE;
   strcpy(game.name, "first");

   /* What is saved is what is loaded, and the same moment gives the same bytes */
   with_new                = true;
   session.audio_rate_part = 1;
   session.audio_remainder = 1234567;
   session.skip_counter    = 2;
   inputs.num_terms        = 77;
   fill(1);
   size = state_size(&machine);
   CHECK(size && size < sizeof(data));
   memset(again, 0xAA, sizeof(again));
   CHECK(state_save(&machine, data, size, true) && state_save(&machine, again, size, true));
   CHECK(!memcmp(data, again, size));
   fill(2);
   session.audio_remainder = 0;
   session.skip_counter    = 0;
   inputs.num_terms        = 0;
   CHECK(state_load(&machine, data, size) && memory[0] == 1 && memory[199] == 1);
   CHECK(session.audio_remainder == 1234567 && session.skip_counter == 2 && inputs.num_terms == 77);

   /* Cut off, or with any one bit wrong */
   for (i = 0; i < size; i++)
      accepted += !refuses(data, i);
   CHECK(accepted <= 3);      /* where a whole one of the emulator itself ends */
   for (i = 0; i < size; i++)
      for (bit = 0; bit < 8; bit++)
      {
         memcpy(copy, data, size);
         copy[i] ^= (UINT8)(1 << bit);
         if (!refuses(copy, size))
         {
            printf("byte %u, bit %u is not noticed\n", (unsigned)i, bit);
            failures++;
         }
      }

   /* One that the frontend keeps has no checksum, which it says itself */
   CHECK(state_save(&machine, again, size, false));
   CHECK(state_load(&machine, again, size));
   again[size - 1] ^= 1;
   CHECK(refuses(again, size));

   /* Another game, with a name as long and with another one */
   strcpy(game.name, "third");
   CHECK(refuses(data, size));
   strcpy(game.name, "second");
   CHECK(refuses(data, size));
   strcpy(game.name, "first");

   /* An older one, without the blocks that have been added */
   with_new = false;
   old_size = state_size(&machine);
   CHECK(old_size < size && state_save(&machine, again, old_size, true));
   with_new = true;
   fill(3);
   CHECK(state_load(&machine, again, old_size) && memory[0] == 1);

   /* The emulator's own files are checked the same way */
   fill(4);
   state_save_file(&machine, "file");
   fill(5);
   state_load_file(&machine, "file");
   CHECK(memory[0] == 4);
   fill(5);
   strcpy(game.name, "third");
   state_load_file(&machine, "file");
   CHECK(memory[0] == 5);
   strcpy(game.name, "first");
   stored_size -= 3;
   state_load_file(&machine, "file");
   CHECK(memory[0] == 5);
   free(stored);

   printf(failures ? "state_test: %u failed\n" : "state_test: ok\n", failures);
   return failures != 0;
}
