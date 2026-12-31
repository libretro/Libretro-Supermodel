/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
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
 * Namco23Render.c
 *
 * The picture of the Namco System 23 on a GPU: see Namco23Render.h.
 *
 * What Namco23Geometry.c and Namco23Picture.c have for a frame goes to Namco22/Namco22RenderCore.c, which draws it:
 * the chips of both boards do nearly the same.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco22/Namco22RenderCore.h"
#include "Namco23Render.h"

#define TEXEL_PAGES   8
#define TILES         0x200000
#define LOOK          8
#define VERTICES      24             /* for each polygon there is room for so many, which few need */
#define SCENE(r)      ((const namco23_scene_t *)(r)->scene)

/******************************************************************************
 Memory
******************************************************************************/

/* The low 16 bits of the numbers of the tiles, and the high one with how they are turned */
static void send_tiles(namco22_render_t *r, const UINT32 *tiles, UINT32 count)
{
   enum { PART = 64 * RHI_BANK_WIDTH };
   UINT16 *words = r->sent_text;     /* which has room for that, and is made new after this */
   UINT32 at, i;

   for (at = 0; at < TILES; at += PART)
   {
      for (i = 0; i < PART; i++)
         words[i] = (UINT16)(at + i < count ? tiles[at + i] >> 8 : 0);
      namco22_render_upload(r, PAGE_TILES, at / RHI_BANK_WIDTH, PART / RHI_BANK_WIDTH, words);
   }
   for (at = 0; at < TILES; at += PART * 4)
   {
      memset(words, 0, PART * sizeof(*words));
      for (i = 0; i < PART * 4 && at + i < count; i++)
      {
         const UINT32 tile = tiles[at + i];
         const UINT32 turn = (tile >> 29) << 1 | (tile >> 24 & 1);
         words[i >> 2]    |= (UINT16)(turn << ((i >> 1 & 1) * 8 + ((i & 1) ? 0 : 4)));
      }
      namco22_render_upload(r, PAGE_FRAME, ROW_TURNS + at / 4 / RHI_BANK_WIDTH, PART / RHI_BANK_WIDTH, words);
   }
}

static void send_memory(namco22_render_t *r)
{
   const namco23_picture_memory_t *memory = namco23_picture_memory(SCENE(r)->picture);
   unsigned page;

   for (page = 0; page < TEXEL_PAGES; page++)
      namco22_render_upload_all(r, PAGE_TEXELS + page, 0, RHI_BANK_HEIGHT, &memory->texels[page * RHI_BANK_WIDTH * RHI_BANK_HEIGHT * 2]);
   send_tiles(r, memory->tiles, (memory->tile_mask | 0xFF) + 1);
}

static unsigned send_frame(namco22_render_t *r)
{
   const namco23_scene_t *scene           = SCENE(r);
   const namco23_layers_t *layers         = namco23_picture_layers(scene->picture);
   const namco23_picture_memory_t *memory = namco23_picture_memory(scene->picture);
   const UINT16 *gamma                    = &memory->mixer[NAMCO23_GAMMA];
   tables_t *to                           = &r->tables;
   int i;

   namco22_render_send_text(r, layers->text);
   namco22_render_upload(r, PAGE_FRAME, ROW_PENS, NAMCO23_COLOURS * 2 / RHI_BANK_WIDTH, layers->pens);
   namco22_render_upload(r, PAGE_FRAME, ROW_STENCIL, NAMCO23_STENCIL / RHI_BANK_WIDTH, memory->stencil);
   if (scene->frame->sprite_count)
   {
      namco22_render_upload(r, PAGE_FRAME, ROW_SPRITES, SCREEN_ROWS, layers->sprites);
      namco22_render_upload(r, PAGE_FRAME, ROW_NUMBERS, SCREEN_ROWS, layers->sprite_numbers);
   }
   memcpy(to->text[0], layers->text_mix, sizeof(layers->text_mix));
   for (i = 0; i < 0x300; i++)
      to->gamma[i >> 8][i & 0xFF] = gamma[i] & 0xFF;
   to->background[0] = (UINT16)layers->background;
   to->background[1] = (UINT16)(layers->background >> 16);
   to->place[7]      = (UINT16)(memory->tile_mask >> 8);
   namco22_render_send_tables(r, 0);
   r->look_count     = scene->frame->polygon_count + scene->frame->sprite_count;
   return scene->frame->count * VERTICES * (layers->polygon_alpha != 0xFF ? 2 : 1) + MOST_VERTICES + (scene->frame->sprite_count + 1) * 6;
}

/******************************************************************************
 Polygons and Sprites
******************************************************************************/

/*
 * A texel is what a coordinate has without its fraction, which for those below 0 is the next higher whole one. The
 * shader has to add a little to them, since most are whole and the way there loses some of it: -1 would become 0.
 * So all of a polygon that is below 0 goes to where the same texels are above it. The larger they are, the more
 * is lost, so that those past 0x1000 come back. One with the same texel all over takes the middle of that, which
 * nothing that is lost can leave. Returns how many times 0x1000 it went up.
 * @moves: whether it can. A stencil's holes are at the same place there for v, but not for u.
 */
static INT32 move_texels(const namco23_corner_t *corners, int count, int which, bool moves, float *base)
{
   float least = 65536.0f;
   float most  = -65536.0f;
   INT32 times;
   int i;

   for (i = 0; i < count; i++)
   {
      const float value = *base + corners[i].values[which] / corners[i].values[0];

      least = MIN(least, value);
      most  = MAX(most, value);
   }
   if (most - least < 1.0f / 64.0f)
   {
      const float texel = (float)(INT32)(least + (least < 0.0f ? -1.0f : 1.0f) / 64.0f);

      least  = texel;
      most   = texel;
      *base += texel + (texel < 0.0f ? -0.5f : 0.5f) - (*base + corners[0].values[which] / corners[0].values[0]);
   }
   if (!moves)
      return 0;
   if (least >= 0.0f)
   {
      times  = -(INT32)((least + 1.0f / 16.0f) / 4096.0f);
      *base += (float)times * 4096.0f;
      return times;
   }
   if (most > 0.0f || least < -65536.0f)
      return 0;
   times  = (INT32)(-least / 4096.0f) + 1;
   *base += (float)times * 4096.0f + 1.0f - 1.0f / 512.0f;
   return times;
}

/*
 * How the background is seen through polygons, and only that, whatever is behind them: DRAW_MIXED is for those that
 * are drawn once, where the alpha is a part of the fade. If only one of the pens has it, there is the background
 * first and then what is blended with it.
 */
enum { DRAW_MIXED = 0, DRAW_BELOW, DRAW_BLENDED };

/* What is left of a colour after two steps to others, and the one that is a single step to the same */
static UINT32 fold(UINT32 first, UINT32 first_factor, UINT32 second, UINT32 second_factor, UINT32 *factor)
{
   const UINT32 a    = first_factor == 0xFF ? 0x100 : first_factor;
   const UINT32 b    = second_factor == 0xFF ? 0x100 : second_factor;
   const UINT32 left = MIN((a * b + 0x80) >> 8, 0xFE);
   UINT32 rgb        = 0;
   int k;

   for (k = 16; k >= 0; k -= 8)
   {
      const UINT32 sum = (first >> k & 0xFF) * (0x100 - a) * b + (second >> k & 0xFF) * (0x100 - b) * 0x100;
      rgb             |= MIN((sum / 0x100 + (0x100 - left) / 2) / (0x100 - left), 0xFF) << k;
   }
   *factor = left;
   return rgb;
}

static void put_polygon(namco22_render_t *r, const namco23_frame_t *frame, const namco23_layers_t *layers, unsigned number, int how)
{
   const UINT32 index         = frame->order[number];
   const namco23_polygon_t *q = &frame->polygons[index];
   unsigned look              = index;
   unsigned pen               = q->palette;
   unsigned shift             = 0;
   unsigned mask              = 0xFF;
   UINT32 fade_rgb            = layers->fade_rgb;
   UINT32 fade                = layers->polygon_fade;
   UINT32 alpha               = 0xFF;
   UINT32 bank                = q->bank;
   float base[3];
   common_t c;

   if (!namco22_render_has_room(r, MOST_VERTICES))
      return;
   if (how == DRAW_BLENDED)
      alpha = layers->polygon_alpha;
   else if (q->clears || how == DRAW_BELOW)
   {
      fade_rgb = layers->background;
      fade     = 0;
      if (how == DRAW_BELOW)
      {
         if (r->look_count >= r->system->looks)
            return;
         look = r->look_count++;
      }
   }
   else if (layers->polygon_alpha != 0xFF && q->all_alpha)
      fade_rgb = fold(layers->behind, layers->polygon_alpha, layers->fade_rgb, layers->polygon_fade, &fade);
   if (q->mode & 4)
   {
      pen  += 0xEC;
      mask  = 3;
      shift = 2 * (~q->mode & 3u);
   }
   else if (q->mode & 2)
   {
      pen  += 0xE0;
      mask  = 15;
      shift = 4 * (~q->mode & 1u);
   }
   namco22_render_set_look(&r->looks[look * LOOK], layers->fog_rgb, fade_rgb, fade, q->polygon_fade, alpha, q->alpha_pen);
   memcpy(base, q->base, sizeof(base));
   move_texels(&frame->corners[q->first], q->corners, 1, !q->stencil, &base[0]);
   bank -= (UINT32)move_texels(&frame->corners[q->first], q->corners, 2, true, &base[1]) << 12;
   c.bits  = (UINT8)(IS_TEXTURED | IS_SHADED | IS_SUPER | (q->over_text ? IS_OVER_TEXT : 0));
   c.fog   = (UINT8)(0xFF - q->fog);
   c.pen   = pen;
   c.kind  = (float)((bank >> 12 & 15) | (bank & KIND_BANK_4) | shift << 4 | mask << 8 | KIND_SYSTEM_23
         | (q->stencil ? KIND_STENCIL : 0) | (q->half ? KIND_HALF : 0));
   c.look  = (float)look;
   c.depth = (float)(number + 1) / (float)(frame->count + 1);
   namco22_render_put_polygon(r, &c, (const render_corner_t *)&frame->corners[q->first], q->corners, base);
}

static void put_sprite(namco22_render_t *r, const namco23_frame_t *frame, const namco23_layers_t *layers, unsigned number)
{
   const namco23_sprite_t *s = &frame->sprites[number];
   const int x               = s->x + s->columns * s->width;
   const int y               = s->y + s->rows * s->height;
   const int left            = MAX(MIN(s->x, x), s->left);
   const int top             = MAX(MIN(s->y, y), s->top);
   const int right           = MIN(MAX(s->x, x), s->right);
   const int bottom          = MIN(MAX(s->y, y), s->bottom);
   const unsigned look       = frame->polygon_count + number;
   common_t c;

   if (left >= right || top >= bottom || !namco22_render_has_room(r, 6))
      return;
   namco22_render_set_look(&r->looks[look * LOOK], layers->fog_rgb, layers->fade_rgb, s->fades ? layers->fade : 0xFF, 0xFFFFFF, s->alpha,
         s->all_alpha ? 0x100 : layers->alpha_pen);
   r->looks[look * LOOK + 7] = (UINT16)(number + 1);
   c.bits  = (UINT8)(IS_SPRITE | IS_SUPER | (s->over_text ? IS_OVER_TEXT : 0));
   c.fog   = (UINT8)(0xFF - s->fog);
   c.pen   = 0;
   c.kind  = (float)KIND_SYSTEM_23;
   c.look  = (float)look;
   c.depth = ((float)s->behind + 0.5f) / (float)(frame->count + 1);
   namco22_render_put_rectangle(r, &c, left, top, right, bottom);
}

static bool is_blended(const namco23_frame_t *frame, const namco23_layers_t *layers, unsigned number)
{
   const namco23_polygon_t *q = &frame->polygons[frame->order[number]];
   return layers->polygon_alpha != 0xFF && !q->all_alpha && !q->clears;
}

static void put(namco22_render_t *r, bool over_text, unsigned part)
{
   const namco23_frame_t *frame   = SCENE(r)->frame;
   const namco23_layers_t *layers = namco23_picture_layers(SCENE(r)->picture);
   unsigned i;

   if (part == PART_POLYGONS)
   {
      if (over_text)
         return;
      for (i = frame->count; i-- > 0; )
         put_polygon(r, frame, layers, i, is_blended(frame, layers, i) ? DRAW_BELOW : DRAW_MIXED);
      namco22_render_put_background(r, 0);
   }
   else if (part == PART_TRANSLUCENT)
   {
      if (over_text)
         return;
      for (i = 0; i < frame->count && layers->polygon_alpha != 0xFF; i++)
         if (is_blended(frame, layers, i))
            put_polygon(r, frame, layers, i, DRAW_BLENDED);
   }
   else
      for (i = 0; i < frame->sprite_count; i++)
         if (frame->sprites[i].over_text == over_text && (frame->sprites[i].alpha != 0xFF) == (part == PART_TRANSLUCENT_SPRITES))
            put_sprite(r, frame, layers, i);
}

/******************************************************************************
 Interface
******************************************************************************/

bool namco23_render_create(render3d_t *render, const rhi_backend_t *rhi, bool wide_screen)
{
   static const namco22_render_system_t system =
   {
      "Namco System 23", SCREEN_WIDTH, RHI_NAMCO23_PAGES, NAMCO23_MAX_POLYGONS + NAMCO23_MAX_SPRITES, LOOK, true, true, send_memory, send_frame, put
   };
   return namco22_render_create_for(render, rhi, wide_screen, &system);
}

void namco23_render_attach(void *object, const namco23_scene_t *scene)
{
   namco22_render_attach_scene((namco22_render_t *)object, scene);
}

int namco23_render_extension(const void *object)
{
   return ((const namco22_render_t *)object)->extension;
}

void namco23_render_draw(void *object)
{
   namco22_render_draw_scene((namco22_render_t *)object);
}
