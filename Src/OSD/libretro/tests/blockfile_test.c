/* Checks the save state container: what is measured is what is written and what
 * a written state is recognised by, and unsound files are refused. */
#include <stdio.h>
#include <string.h>

#include "BlockFile.h"

static int failures;

#define CHECK(x) \
   do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void save(blockfile_t *file, bool optional)
{
   static const uint32_t words[4] = { 1, 2, 3, 4 };
   const uint8_t flag             = 1;

   blockfile_new_block(file, "first", "a comment");
   blockfile_write(file, words, sizeof(words));
   if (optional)
   {
      blockfile_new_block(file, "optional", "");
      blockfile_write(file, &flag, sizeof(flag));
   }
   blockfile_new_block(file, "last", "another");
   blockfile_write_string(file, "game");
   blockfile_write(file, &flag, sizeof(flag));
}

static size_t make(uint8_t *data, size_t size, bool optional)
{
   blockfile_t file;

   blockfile_open_write(&file, data, size);
   save(&file, optional);
   return blockfile_finish(&file) ? file.offset : 0;
}

int main(void)
{
   static const char *const optional[] = { "other", "optional", NULL };
   uint8_t data[256], copy[256];
   uint32_t words[4];
   blockfile_t layout, file;
   size_t size, i;
   bool flag = false;
   char game[5];

   blockfile_measure(&layout);
   save(&layout, true);
   CHECK(blockfile_finish(&layout));

   size = make(data, sizeof(data), true);
   CHECK(size == layout.offset);
   CHECK(make(copy, size, true) == size);       /* it fits exactly */
   CHECK(!make(copy, size - 1, true));

   /* the size of the last block counts, too */
   blockfile_open_read(&file, data, size);
   CHECK(blockfile_matches(&file, &layout, NULL, NULL, NULL));
   CHECK(blockfile_matches(&file, &layout, optional, NULL, NULL));
   layout.blocks[layout.block_count - 1].size++;
   CHECK(!blockfile_matches(&file, &layout, NULL, NULL, NULL));
   layout.blocks[layout.block_count - 1].size--;

   CHECK(blockfile_find_block(&file, "last"));
   CHECK(blockfile_read(&file, game, sizeof(game)) && !strcmp(game, "game"));
   CHECK(blockfile_read_bool(&file, &flag) && flag);
   CHECK(!file.error && !blockfile_read(&file, game, 1) && file.error);

   blockfile_open_read(&file, data, size);
   CHECK(!blockfile_find_block(&file, "missing") && !file.error);
   CHECK(blockfile_find_block(&file, "first"));
   CHECK(blockfile_read(&file, words, sizeof(words)) && words[3] == 4);
   CHECK(!blockfile_read(&file, words, 1));     /* not into the next block */

   /* a block can be overwritten in place */
   words[3] = 5;
   blockfile_open_write(&file, data, size);
   CHECK(blockfile_find_block(&file, "first"));
   blockfile_write(&file, words, sizeof(words));
   blockfile_open_read(&file, data, size);
   CHECK(!file.error && blockfile_matches(&file, &layout, NULL, NULL, NULL));

   /* a state from before a block was there */
   size = make(data, sizeof(data), false);
   blockfile_open_read(&file, data, size);
   CHECK(!blockfile_matches(&file, &layout, NULL, NULL, NULL));
   CHECK(blockfile_matches(&file, &layout, optional, NULL, NULL));

   /* and one with a block that nothing writes any more */
   {
      static const char *const former[] = { "older", "gone", NULL };
      blockfile_open_write(&file, copy, sizeof(copy));
      blockfile_new_block(&file, "gone", "");
      blockfile_write(&file, words, sizeof(words));
      save(&file, true);
      CHECK(blockfile_finish(&file));
      i = file.offset;
      blockfile_open_read(&file, copy, i);
      CHECK(!blockfile_matches(&file, &layout, optional, NULL, NULL));
      CHECK(blockfile_matches(&file, &layout, optional, former, NULL));
      CHECK(!blockfile_matches(&file, &layout, optional, optional, NULL));
   }

   /* cut off anywhere */
   for (i = 0; i < size; i++)
   {
      blockfile_open_read(&file, data, i);
      CHECK(!blockfile_matches(&file, &layout, optional, NULL, NULL));
   }
   /* and with any header byte changed it is either refused or stays in bounds */
   for (i = 0; i < size * 256; i++)
   {
      memcpy(copy, data, size);
      copy[i / 256] = (uint8_t)i;
      blockfile_open_read(&file, copy, size);
      if (blockfile_find_block(&file, "last"))
         CHECK(file.offset <= size && file.block_end <= size);
   }

   puts(failures ? "FAILED" : "OK");
   return failures != 0;
}
