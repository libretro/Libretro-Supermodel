/* The Real3D: textures from the FIFO into the texture RAM, a texture with
 * less data than its header asks for, and what a renderer in its own thread
 * is given. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Model3/Real3D.h"
#include "OSD/Logger.h"

void InfoLog(const char *fmt, ...) { (void)fmt; }
enum Result ErrorLog(const char *fmt, ...) { (void)fmt; return FAIL; }
void DebugLogMessage(const char *fmt, ...) { (void)fmt; }
void ppc_set_irq_line(int line) { (void)line; }

static unsigned failures;
#define CHECK(what) do { if (!(what)) { printf("%s:%d: %s\n", __FILE__, __LINE__, #what); failures++; } } while (0)

static real3d_t gpu;
static irq_t irq;
static bus_t bus;
static const UINT16 *renderer_textures;
static unsigned uploads, last_upload[5];

static void attach_memory(void *object, const UINT32 *lo, const UINT32 *hi, const UINT32 *poly, const UINT32 *vrom,
      const UINT16 *textures)
{
   (void)object; (void)lo; (void)hi; (void)poly; (void)vrom;
   renderer_textures = textures;
}

static void upload_textures(void *object, unsigned level, unsigned x, unsigned y, unsigned width, unsigned height)
{
   (void)object;
   uploads++;
   last_upload[0] = level;
   last_upload[1] = x;
   last_upload[2] = y;
   last_upload[3] = width;
   last_upload[4] = height;
}

static void set_stepping(void *object, int stepping) { (void)object; (void)stepping; }
static void set_flag(void *object, bool enable) { (void)object; (void)enable; }
static float los_value(void *object, int layer) { (void)object; return (float)layer; }
static void frame(void *object) { (void)object; }

static void start(bool multi_threaded)
{
   static UINT32 vrom[16];
   real3d_renderer_t renderer;

   renderer.object            = NULL;
   renderer.attach_memory     = attach_memory;
   renderer.set_stepping      = set_stepping;
   renderer.upload_textures   = upload_textures;
   renderer.set_sun_clamp     = set_flag;
   renderer.set_block_culling = set_flag;
   renderer.los_value         = los_value;
   renderer.render_frame      = frame;

   real3d_free(&gpu);
   irq_reset(&irq);
   bus_init(&bus, NULL);
   CHECK(real3d_init(&gpu, (const UINT8 *)vrom, &bus, &irq, 0x100, multi_threaded));
   real3d_set_stepping(&gpu, 0x20);
   real3d_reset(&gpu);
   real3d_attach_renderer(&gpu, &renderer);
   real3d_begin_vblank(&gpu);
   real3d_end_vblank(&gpu);
   uploads = 0;
}

/* The word of a 16-bit texture that the texel at (x, y) is, counted from the
 * start of its data: tiles of 8x8, in each the texels in fours, two by two */
static unsigned texel_word(unsigned width, unsigned x, unsigned y)
{
   const unsigned tile = (y / 8) * (width / 8) + x / 8;
   const unsigned xx   = x & 7, yy = y & 7;
   return tile * 64 + (yy >> 1) * 16 + (xx >> 1) * 4 + (yy & 1) * 2 + ((xx & 1) ^ 1);
}

/* A texture without mipmaps into the FIFO: @words 16-bit words of data, each its index + 1 */
static void send_texture(UINT32 header, unsigned words)
{
   unsigned i;
   real3d_write_texture_fifo(&gpu, 8 * ((words + 1) / 2) + 12);
   real3d_write_texture_fifo(&gpu, header);
   for (i = 0; i < words; i += 2)
      real3d_write_texture_fifo(&gpu, ((i + 2) << 16) | (i + 1));
   real3d_flush(&gpu);
}

/* 16 bits, no mipmaps, 32 << w wide and 32 << h high, at 32 * x, 32 * y */
#define HEADER(w, h, x, y) (0x01800000u | ((UINT32)(h) << 17) | ((UINT32)(w) << 14) | ((UINT32)(y) << 7) | (UINT32)(x))

static void test_decoding(void)
{
   unsigned x, y, wrong = 0;

   start(false);
   send_texture(HEADER(1, 0, 3, 2), 64 * 32);
   for (y = 0; y < 32; y++)
      for (x = 0; x < 64; x++)
         if (gpu.texture_ram[(64 + y) * 2048 + 96 + x] != (UINT16)(texel_word(64, x, y) + 1))
            wrong++;
   CHECK(wrong == 0);
   CHECK(gpu.texture_ram[64 * 2048 + 95] == 0 && gpu.texture_ram[64 * 2048 + 160] == 0);
   CHECK(uploads == 1 && last_upload[1] == 96 && last_upload[2] == 64 && last_upload[3] == 64 && last_upload[4] == 32);
   CHECK(gpu.fifo_idx == 0);
}

/* A header for 256x256 with the data of one row of tiles and a half: what
 * there is no data for stays as it was, and nothing past the data is read */
static void test_short_texture(void)
{
   unsigned i, x, y, wrong = 0;

   start(false);
   for (i = 0; i < 2048 * 2048; i++)
      gpu.texture_ram[i] = 0xABCD;
   send_texture(HEADER(3, 3, 0, 0), 64 * 32 + 64 * 16);
   for (y = 0; y < 256; y++)
   {
      for (x = 0; x < 256; x++)
      {
         const UINT16 texel = gpu.texture_ram[y * 2048 + x];
         const bool sent    = y < 8 || (y < 16 && x < 128);
         if (texel != (sent ? (UINT16)(texel_word(256, x, y) + 1) : 0xABCD))
            wrong++;
      }
   }
   CHECK(wrong == 0);
}

/* The renderer's copy of the texture RAM has a texture after the sync, and
 * the renderer hears of it at the start of its frame */
static void test_snapshot(void)
{
   start(true);
   send_texture(HEADER(0, 0, 1, 1), 32 * 32);
   CHECK(uploads == 0);
   CHECK(renderer_textures != gpu.texture_ram);
   CHECK(renderer_textures[32 * 2048 + 32] == 0);
   real3d_sync_snapshots(&gpu);
   CHECK(renderer_textures[32 * 2048 + 32] == (UINT16)(texel_word(32, 0, 0) + 1));
   CHECK(!memcmp(renderer_textures, gpu.texture_ram, 2048 * 2048 * 2));
   real3d_begin_frame(&gpu);
   CHECK(uploads == 1 && last_upload[1] == 32 && last_upload[2] == 32);
   real3d_begin_frame(&gpu);
   CHECK(uploads == 1);
}

/* What is written after the ping-pong bit has flipped waits in the low culling
 * RAM, at a place that the game picks, for the vertical blank */
static void test_buffered_writes(void)
{
   static const UINT32 places[] = { 0, 0x80000, 0xFFFF0, 0xFFFFD, 0xFFFFE, 0xFFFFF, 0x100000, 0x80000000, 0xFFFFFFFF };
   UINT32 i, k;

   for (i = 0; i < sizeof(places) / sizeof(places[0]); i++)
   {
      start(false);
      real3d_write_configuration_register(&gpu, 0, places[i]);
      real3d_flip_ping_pong_bit(&gpu);
      for (k = 0; k < 64; k++)
         real3d_write_polygon_ram(&gpu, (k + (k & 32) * 100) * 4, k + 1);
      CHECK(gpu.poly_ram[0] == 0);
      real3d_begin_vblank(&gpu);
      if (places[i] <= 0x80000)
         for (k = 0; k < 64; k++)
            CHECK(gpu.poly_ram[k + (k & 32) * 100] == k + 1);
   }

   /* The game writes over the size of the block */
   start(false);
   real3d_write_configuration_register(&gpu, 0, 0x100);
   real3d_flip_ping_pong_bit(&gpu);
   real3d_write_polygon_ram(&gpu, 0, 1);
   real3d_write_low_culling_ram(&gpu, 0x101 * 4, 0x7FFFFFFF);
   real3d_write_polygon_ram(&gpu, 4, 2);
   real3d_begin_vblank(&gpu);
   CHECK(gpu.poly_ram[0] == 0);
}

int main(void)
{
   test_decoding();
   test_short_texture();
   test_snapshot();
   test_buffered_writes();
   real3d_free(&gpu);
   if (failures)
   {
      printf("real3d_test: %u failed\n", failures);
      return 1;
   }
   printf("real3d_test: ok\n");
   return 0;
}
