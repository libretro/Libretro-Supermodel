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
 * New3D.c
 *
 * The accurate renderer of the Real3D's scenes.
 *
 * Every frame the scene in the culling RAM is walked from its viewports down
 * to the models. Their polygons are sorted by material and decoded straight
 * into the memory the GPU reads. Models in ROM are decoded once.
 */

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <retro_atomic.h>

#include "New3D.h"
#include "New3DGL.h"
#include "Graphics/Mat4.h"

#define NEAR_PLANE      1e-3f
#define BYTE_TO_FLOAT(b) ((2.0f * (b) + 1.0f) * (float)(1.0 / 255.0))

/* Culling nodes below one another. More than any game has: loops end here. */
#define MAX_NODE_DEPTH  128
/* Viewports in a scene, for the same reason */
#define MAX_VIEWPORTS   1024

#define CULLING_RAM_LO_WORDS 0x100000
#define CULLING_RAM_HI_WORDS 0x40000
#define POLY_RAM_WORDS       0x100000
#define VROM_WORDS           0x1000000

/* Levels of the texture sheet the hardware keeps. The 1x1 one is not among
 * them. */
#define BANK_LEVELS     11

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

/*
 * Polygons
 *
 * 0x00:
 * xxxxxx-- -------- -------- --------     Specular
 * ------x- -------- -------- --------     Clockwise winding
 * -------x xxxxxxxx xxxxxx-- --------     Polygon number (not always present)
 * -------- -------- ------xx --------     Discard
 * -------- -------- -------- x-------     Enable specular
 * -------- -------- -------- -x------     0 = Triangle, 1 = Quad
 * -------- -------- -------- --x-----     Poly is points
 * -------- -------- -------- ---x----     Anti-aliasing
 * -------- -------- -------- ----x---     Vertex 3 shared from previous polygon
 * -------- -------- -------- -----x--     Vertex 2 shared from previous polygon
 * -------- -------- -------- ------x-     Vertex 1 shared from previous polygon
 * -------- -------- -------- -------x     Vertex 0 shared from previous polygon
 *
 * 0x01:
 * xxxxxxxx xxxxxxxx xxxxxxxx--------      Polygon normal X coordinate(2.22 fixed point)
 * -------- -------- -------- x-------     Edge on translucency: a contour texture has a smooth edge
 * -------- -------- -------- -x------     UV scale (0 = 13.3, 1 = 16.0)
 * -------- -------- -------- --x-----     Fixed shading (seems to only be enabled if lighting is enabled)
 * -------- -------- -------- ---x----     1 = Double-sided polygon
 * -------- -------- -------- ----x---     1 = smooth shading, 0 = flat shading
 * -------- -------- -------- -----x--     If set, this is the last polygon
 * -------- -------- -------- ------x-     Poly color, 1 = RGB, 0 = color table
 * -------- -------- -------- -------x     No los return (line of sight)
 *
 * 0x02:
 * xxxxxxxx xxxxxxxx xxxxxxxx --------     Polygon normal Y coordinate(2.22 fixed point)
 * -------- -------- -------- xxx-----     Microtexture texture number 0-7
 * -------- -------- -------- ---x----     Microtexture enabled
 * -------- -------- -------- ----xx--     Microtexture min lod
 * -------- -------- -------- ------x-     Texture U mirror enable
 * -------- -------- -------- -------x     Texture V mirror enable
 *
 * 0x03:
 * xxxxxxxx xxxxxxxx xxxxxxxx --------     Polygon normal Z coordinate(2.22 fixed point)
 * -------- -------- -------- x-------     X wrap smoothing
 * -------- -------- -------- -x------     Y wrap smoothing
 * -------- -------- -------- --xxx---     Texture width(in 8-pixel tiles)
 * -------- -------- -------- -----xxx     Texture height(in 8-pixel tiles)
 *
 * 0x04:
 * xxxxxxxx xxxxxxxx xxxxxxxx --------     Color (RGB888 or two 12-bit indexes, sensor color and color)
 * -------- -------- -------- x-------     Translator map enable (multiplies colour values by 16)
 * -------- -------- -------- -x------     Texture page
 * -------- -------- -------- ---xxxxx     Upper 5 bits of texture U coordinate
 *
 * 0x05:
 * xxxxxxxx xxxxxxxx xxxxxxxx --------     Texture NP
 * -------- -------- -------- x-------     Low bit of texture U coordinate
 * -------- -------- -------- ---xxxxx     Low 5 bits of texture V coordinate
 *
 * 0x06:
 * x------- -------- -------- --------     Alpha testing / contour
 * -xxxxxxx -------- -------- --------     Translator map offset?
 * -------- xxxxxx-- -------- --------     Polygon transparency 0-32
 * -------- ------x- -------- --------     Translucency pattern select: which half of a checkerboard
 * -------- -------x -------- --------     1 = disable lighting
 * -------- -------- xxxxx--- --------     Polygon light modifier(Amount that a luminous polygon will burn through fog. Valid range is 0.0 to 1.0. 0.0 is completely fogged; 1.0 has no fog.)
 * -------- -------- -----x-- --------     Texture enable
 * -------- -------- ------xx x-------     Texture format
 * -------- -------- -------- -xx-----     Shininess
 * -------- -------- -------- ---x----     High priority
 * -------- -------- -------- ----x---     Layered polygon
 * -------- -------- -------- -----xxx     Translucency mode
 */

#define POLY_HEADER_WORDS 7
#define POLY_VERTEX_WORDS 4

#define POLY_SPECULAR(h)         (((h)[0] & 0x80) != 0)
#define POLY_SPECULAR_VALUE(h)   ((float)((h)[0] >> 26) / 63.0f)     /* 63 matches the decompiled library */
#define POLY_DISCARD(h)          (((h)[0] & 0x300) == 0x300)
#define POLY_HALF_ALPHA(h)       (((h)[0] & 0x300) == 0x200)
#define POLY_NUM_VERTICES(h)     (((h)[0] & 0x40) ? 4 : 3)
#define POLY_SHARED(h)           ((h)[0] & 0xF)

#define POLY_UV_SCALE(h)         (((h)[1] & 0x40) ? 1.0f : 1.0f / 8.0f)
#define POLY_DOUBLE_SIDED(h)     (((h)[1] & 0x10) != 0)
#define POLY_LAST(h)             (((h)[1] & 0x4) != 0)
#define POLY_TRANS_EDGE(h)       (((h)[1] & 0x80) != 0)
#define POLY_RGB(h)              (((h)[1] & 0x2) != 0)
#define POLY_FIXED_SHADING(h)    (((h)[1] & 0x20) != 0)
#define POLY_SMOOTH_SHADING(h)   (((h)[1] & 0x8) != 0)
#define POLY_NO_LOS_RETURN(h)    (((h)[1] & 0x1) != 0)

#define POLY_MIRROR_U(h)         (((h)[2] & 0x2) != 0)
#define POLY_MIRROR_V(h)         (((h)[2] & 0x1) != 0)
#define POLY_MICRO_TEXTURE(h)    (((h)[2] & 0x10) != 0)
#define POLY_MICRO_ID(h)         ((int)(((h)[2] >> 5) & 7))
#define POLY_MICRO_MIN_LOD(h)    ((int)(((h)[2] >> 2) & 3))

#define POLY_TEX_SIZE(field)     (32 << ((field) >= 6 ? 0 : (field)))
#define POLY_TEX_WIDTH(h)        POLY_TEX_SIZE(((h)[3] >> 3) & 7)
#define POLY_TEX_HEIGHT(h)       POLY_TEX_SIZE((h)[3] & 7)
#define POLY_SMOOTH_U(h)         (((h)[3] & 0x80) != 0)
#define POLY_SMOOTH_V(h)         (((h)[3] & 0x40) != 0)

#define POLY_COLOUR_INDEX(h)     (((h)[4] >> 8) & 0xFFF)
#define POLY_TRANSLATOR_MAP(h)   (((h)[4] & 0x80) != 0)
#define POLY_PAGE(h)             ((int)(((h)[4] >> 6) & 1))
#define POLY_TILE_X(h)           ((((h)[4] & 0x1F) << 1) | (((h)[5] >> 7) & 1))
#define POLY_TILE_Y(h)           ((h)[5] & 0x1F)
#define POLY_TEXTURE_NP(h)       ((float)((h)[5] >> 8))

#define POLY_ALPHA_TEST(h)       (((h)[6] & 0x80000000) != 0)
#define POLY_TRANSLATOR_OFFSET(h) (((h)[6] >> 24) & 0x7F)
#define POLY_TRANSLUCENT(h)      (((h)[6] & 0x800000) == 0)
#define POLY_SECOND_LAYER(h)     (((h)[6] & 0x20000) != 0)
#define POLY_LIGHTING(h)         (((h)[6] & 0x10000) == 0)
#define POLY_LIGHT_MODIFIER(h)   ((float)(((h)[6] >> 11) & 0x1F) * (1.0f / 16.0f))
#define POLY_TEXTURED(h)         (((h)[6] & 0x400) != 0)
#define POLY_TEX_FORMAT(h)       ((int)(((h)[6] >> 7) & 7))
#define POLY_SHININESS(h)        ((float)(((h)[6] >> 5) & 3))        /* 0 to 1 in the SDK */
#define POLY_HIGH_PRIORITY(h)    (((h)[6] & 0x10) != 0)
#define POLY_LAYERED(h)          (((h)[6] & 0x8) != 0)
#define POLY_TEXTURE_ALPHA(h)    (((h)[6] & 0x7) != 0)

/******************************************************************************
 Types
******************************************************************************/

/* A vertex as polygons share it: the first part of rhi_vertex_t */
typedef struct vertex
{
   float position[4];
   float normal[3];
   float tex_coord[2];
   float fixed_shade;
} vertex_t;

/* ...and what all vertices of a polygon have in common: the rest of it */
typedef struct face
{
   float normal[3];
   UINT8 colour[4];
   float texture_np;
} face_t;

typedef char vertex_and_face_are_rhi_vertex[sizeof(vertex_t) + sizeof(face_t) == sizeof(rhi_vertex_t) ? 1 : -1];

typedef struct polygon
{
   vertex_t vertices[4];
   UINT16 tex_coords[4][2];      /* as the model has them */
} polygon_t;

/* A material of the model being decoded */
typedef struct material
{
   new3d_mesh_t mesh;
   UINT64 key;                   /* the bits of the polygon headers that make it up */
   rhi_vertex_t *out;            /* where its next vertex goes, NULL to drop them */
   float u_scale, v_scale;       /* one over the texture's size, 0 with no texture */
   int next;                     /* in the table */
} material_t;

/* Meshes that stay where they are */
typedef struct mesh_block
{
   struct mesh_block *next;
   unsigned used, capacity;
   new3d_mesh_t meshes[1];
} mesh_block_t;

typedef struct mesh_pool
{
   mesh_block_t *first;
   mesh_block_t *current;
} mesh_pool_t;

/* A model in ROM that has been decoded */
typedef struct rom_model
{
   const new3d_mesh_t *meshes;
   unsigned num_meshes;
   UINT32 address;               /* 0 is an empty slot */
   int num_vertices;
   UINT32 drawn;                 /* the frame that it was seen in last */
   UINT32 missing;               /* there was no room for it: r->room then, or 0 */
} rom_model_t;

/*
 * A model that is in RAM, or takes colours from the table there. Most stay the same for long:
 * after some frames its vertices go to where those of models in ROM are, and it is not decoded
 * again before something of it changes.
 */
typedef struct ram_model
{
   UINT32 key;                   /* its address and 1, 0 is an empty slot */
   UINT32 *source;               /* a copy of it, the index of each colour it has from the table, and those colours */
   unsigned capacity;
   unsigned num_words, num_colours;
   const new3d_mesh_t *meshes;
   unsigned num_meshes;
   int num_vertices;
   UINT32 checked;               /* the frame that it was compared with its copy in last */
   UINT32 decoded;               /* the frame that its meshes are for, if they are not kept */
   unsigned same;                /* for how many frames it has been the same, */
   unsigned needed;              /* and for how many it has to be to be kept */
   bool kept;
   bool complete;                /* has no vertices shared from the model before it */
   bool has_quad;
   polygon_t before;             /* if it does, the one that it was decoded after */
   polygon_t last;               /* its last polygon, for the model after it */
} ram_model_t;

#define ROM_MODELS         0x8000   /* slots to begin with. Few games need more. */
#define RAM_MODELS         4096     /* slots, */
#define MAX_RAM_MODELS     3000     /* and how many are used */
#define MAX_RAM_WORDS      0x400000 /* of copies */

/* The vertices of models that are kept have the end of those of models in ROM, until these
 * come close */
#define KEPT_VERTS         250000
#define FIRST_KEPT         (RHI_ROM_VERTS - KEPT_VERTS)
#define KEPT_MARGIN        100000

/* Where decoded vertices go */
enum place
{
   PLACE_ROM,
   PLACE_RAM,                    /* for this frame */
   PLACE_KEPT
};

/* Static vertices that the GPU does not have yet */
#define MOST_STAGED 0x10000      /* to keep room for */

typedef struct staging
{
   rhi_vertex_t *vertices;
   unsigned count, max;
} staging_t;

/* A viewport and its models */
typedef struct node
{
   new3d_viewport_t viewport;
   unsigned first_model;
   unsigned num_models;
} node_t;

/* What culling nodes hand down */
typedef struct node_attributes
{
   int texture_x, texture_y;
   int page;
   float scale;
   float alpha;
   bool no_culling;
} node_attributes_t;

typedef struct lod
{
   float delete_size;
   float blend_factor;
} lod_t;

#define LOD_TABLES       128
#define LODS_PER_TABLE   4
#define LOD_TABLES_WORDS (LOD_TABLES * LODS_PER_TABLE * 2)

typedef struct new3d
{
   const rhi_backend_t *rhi;     /* what to draw with, NULL for OpenGL */
   new3d_gl_t gl;
   rhi_draw_t draw;              /* constants of the current model and mesh */
   int draw_x, draw_y, draw_page;

   const UINT32 *culling_ram_lo; /* 4 MB */
   const UINT32 *culling_ram_hi; /* 1 MB */
   const UINT32 *poly_ram;       /* 4 MB */
   const UINT32 *vrom;           /* 64 MB */
   const UINT16 *texture_ram;    /* 8 MB */

   /* Display */
   float x_ratio, y_ratio;
   unsigned x_offset, y_offset;
   unsigned total_x_res, total_y_res;
   GLuint target;                /* framebuffer to draw to */

   /* Stepping */
   int step;
   int node_offset;              /* to subtract for words 3 and higher of culling nodes */
   float vertex_factor;          /* fixed point conversion for vertices */
   float texture_np_factor;      /* and for texture NP values */

   /* While walking the scene */
   const float *matrix_base;
   const lod_t *lod_tables;
   UINT32 colour_table;          /* in polygon RAM */
   int depth;
   node_attributes_t attributes;
   float matrix[16];             /* modelview */
   float coordinate_system[16];  /* rotation of the viewport's base matrix */
   struct
   {
      float left_z, left_x;
      float top_z, top_y;
      float right_z, right_x;
      float bottom_z, bottom_y;
      float correction;          /* for widescreen */
   } planes;
   UINT32 *siblings;
   unsigned num_siblings, max_siblings;

   /* The scene */
   node_t *nodes;
   unsigned num_nodes, max_nodes;
   new3d_model_t *models;
   unsigned num_models, max_models;

   /* Decoding models */
   polygon_t polygons[2];        /* the current one and the one before: some games
                                    (Sega Bass Fishing) start a model with vertices
                                    shared from the last one of another */
   int last_polygon;
   unsigned *poly_materials;     /* the material of each polygon */
   unsigned max_poly_materials;
   material_t *materials;
   unsigned num_materials, max_materials;
   int *buckets;
   unsigned num_buckets, max_buckets;
   int first_material;
   mesh_pool_t rom_meshes;
   mesh_pool_t ram_meshes;       /* of this frame */
   rom_model_t *rom_models;      /* a hash table */
   unsigned num_rom_models, rom_models_size;
   int num_rom_drawn;            /* vertices of those that were seen in this frame, */
   int num_rom_missing;          /* and of those for which there is no room */
   UINT32 room;                  /* another number whenever there is more */
   int num_decoded;              /* vertices of the last model, */
   bool is_missing;              /* and whether there was no room for it */

   ram_model_t *ram_models;      /* another one, RAM_MODELS long */
   unsigned num_ram_models;
   UINT32 *ram_words;            /* their copies, MAX_RAM_WORDS, */
   unsigned num_ram_words;       /* and how many are taken */
   mesh_pool_t kept_meshes;
   UINT32 frame;

   staging_t rom_staging;
   int num_rom_vertices;         /* that the GPU has */
   staging_t kept_staging;
   int num_kept_vertices;
   int num_kept_drawn;           /* of this frame */
   rhi_vertex_t *ram_map;        /* the dynamic vertices, as the GPU has them */
   int ram_map_size;
   int num_ram_vertices;
   rhi_vertex_t *ram_staging;    /* those that did not fit in the mapping */
   unsigned num_ram_staged, max_ram_staged;
   int ram_half;                 /* with OpenGL the GPU reads one half as the other is written */

   /* The line of sight of each priority layer, as the bits of a float: what
    * the CPU sees, which may run in another thread */
   retro_atomic_int_t los_visible[4];

   retro_atomic_int_t sun_clamp;
   retro_atomic_int_t block_culling;
   bool quads;
   bool edges;                   /* anti-aliased */
   bool wide_screen;
   bool no_white_flash;
   bool kept_overflow;           /* nor for more that are kept */
   bool no_keeping;              /* the ROM vertices need the room */
} new3d_t;

/******************************************************************************
 Helpers
******************************************************************************/

static float float_of(UINT32 bits)
{
   union { UINT32 bits; float value; } u;

   u.bits = bits;
   return u.value;
}

static UINT32 bits_of(float value)
{
   union { UINT32 bits; float value; } u;

   u.value = value;
   return u.bits;
}

/* The 16-bit floats of the Real3D: sign, 6 bits of exponent and 9 of mantissa */
static float float_of_half(UINT32 half)
{
   const UINT32 bits = half << 15;
   UINT32 exponent   = (bits & 0x7E000000) >> 25;

   exponent += exponent <= 31 ? 127 : 127 - 64;
   return float_of((bits & 0x80000000) | (exponent << 23) | ((bits & 0x1FFFFFF) >> 2));
}

static float clamp(float value, float low, float high)
{
   return value < low ? low : high < value ? high : value;
}

/* Makes room for @needed items, keeping those that are there */
static bool reserve(void **items, unsigned *capacity, unsigned needed, size_t item_size)
{
   unsigned size = *capacity ? *capacity : 64;
   void *grown;

   if (needed <= *capacity)
      return true;
   while (size < needed)
      size *= 2;
   if (!(grown = realloc(*items, size * item_size)))
      return false;
   *items    = grown;
   *capacity = size;
   return true;
}

#define MESH_BLOCK 4096

static new3d_mesh_t *mesh_pool_alloc(mesh_pool_t *pool, unsigned count)
{
   mesh_block_t *block = pool->current;

   while (block && block->capacity - block->used < count && block->next)
      block = block->next;
   if (!block || block->capacity - block->used < count)
   {
      const unsigned capacity = count > MESH_BLOCK ? count : MESH_BLOCK;
      mesh_block_t *added     = (mesh_block_t *)malloc(sizeof(*added) + (capacity - 1) * sizeof(added->meshes[0]));

      if (!added)
         return NULL;
      added->next     = NULL;
      added->used     = 0;
      added->capacity = capacity;
      if (block)
         block->next  = added;
      else
         pool->first  = added;
      block           = added;
   }
   pool->current = block;
   block->used  += count;
   return block->meshes + block->used - count;
}

static void mesh_pool_rewind(mesh_pool_t *pool)
{
   mesh_block_t *block;

   for (block = pool->first; block; block = block->next)
      block->used = 0;
   pool->current = pool->first;
}

static void mesh_pool_free(mesh_pool_t *pool)
{
   while (pool->first)
   {
      mesh_block_t *next = pool->first->next;

      free(pool->first);
      pool->first = next;
   }
   pool->current = NULL;
}

/******************************************************************************
 Real3D addresses, in words
******************************************************************************/

static const UINT32 *culling_address(const new3d_t *r, UINT32 address)
{
   address &= 0x00FFFFFF;
   if (address >= 0x800000 && address < 0x800000 + CULLING_RAM_HI_WORDS)
      return &r->culling_ram_hi[address & (CULLING_RAM_HI_WORDS - 1)];
   if (address < CULLING_RAM_LO_WORDS)
      return &r->culling_ram_lo[address];
   return NULL;
}

static const UINT32 *model_address(const new3d_t *r, UINT32 address)
{
   address &= 0x00FFFFFF;
   return address < POLY_RAM_WORDS ? &r->poly_ram[address] : &r->vrom[address];
}

/******************************************************************************
 Materials
******************************************************************************/

/*
 * The table of a model's materials. Meshes are drawn in the order they are in
 * its list, which decides what is seen of coplanar polygons: a new material
 * goes to the front, unless there is another one in its bucket. That one it
 * goes in front of.
 */
#define BUCKET_EMPTY  (-2)
#define LIST_HEAD     (-1)       /* what comes before the first */

static int *next_of(new3d_t *r, int index)
{
   return index == LIST_HEAD ? &r->first_material : &r->materials[index].next;
}

static void link_material(new3d_t *r, int index)
{
   material_t *material = &r->materials[index];
   int *bucket          = &r->buckets[material->key % r->num_buckets];

   if (*bucket != BUCKET_EMPTY)
   {
      int *next      = next_of(r, *bucket);

      material->next = *next;
      *next          = index;
      return;
   }
   material->next    = r->first_material;
   r->first_material = index;
   if (material->next >= 0)
      r->buckets[r->materials[material->next].key % r->num_buckets] = index;
   *bucket = LIST_HEAD;
}

static bool grow_buckets(new3d_t *r)
{
   static const unsigned sizes[] = { 13, 29, 59, 127, 257, 541, 1109, 2357, 5087, 10273, 20753, 42043, 85229,
      172933, 351061 };
   unsigned i, size = 0;
   int index;

   for (i = 0; i < COUNT(sizes) && !size; i++)
   {
      if (sizes[i] > r->num_buckets)
         size = sizes[i];
   }
   if (!size || !reserve((void **)&r->buckets, &r->max_buckets, size, sizeof(*r->buckets)))
      return false;

   r->num_buckets = size;
   for (i = 0; i < size; i++)
      r->buckets[i] = BUCKET_EMPTY;
   index             = r->first_material;
   r->first_material = -1;
   while (index >= 0)
   {
      const int next = r->materials[index].next;

      link_material(r, index);
      index = next;
   }
   return true;
}

/* The bits of a polygon's header that its material depends on */
static UINT64 material_key(const UINT32 *h)
{
   const UINT32 low = (h[3] & 0xFF)                      /* 0-7: texture size, smooth wrapping */
      | (POLY_TILE_X(h) << 8)                            /* 8-13 */
      | (POLY_TILE_Y(h) << 14)                           /* 14-18 */
      | (((h[4] >> 6) & 3) << 19)                        /* 19-20: page, translator map */
      | (((h[1] >> 4) & 1) << 21)                        /* 21: double sided */
      | ((h[6] >> 31) << 22)                             /* 22: alpha test */
      | ((UINT32)POLY_TRANSLUCENT(h) << 23)              /* 23 */
      | ((h[2] & 0xFF) << 24);                           /* 24-31: microtexture, mirroring */
   const UINT32 high = ((h[0] >> 7) & 1)                 /* 32: specular reflection */
      | (((h[1] >> 3) & 1) << 1)                         /* 33: smooth shading */
      | (((h[1] >> 5) & 1) << 2)                         /* 34: fixed shading */
      | ((h[0] >> 26) << 3)                              /* 35-40: specular coefficient */
      | ((h[6] & 0x3FFFF) << 9)                          /* 41-58: the rest of the last word */
      | ((h[1] & 1) << 27)                               /* 59: no line of sight return */
      | (((h[1] >> 7) & 1) << 28)                        /* 60: edge on translucency */
      | ((UINT32)(POLY_TRANSLATOR_OFFSET(h) == 2) << 29); /* 61: inverted texture */

   return ((UINT64)high << 32) | low;
}

static int wrap_mode(bool mirror, bool smooth)
{
   if (mirror)
      return smooth ? NEW3D_WRAP_MIRROR : NEW3D_WRAP_MIRROR_CLAMP;
   return smooth ? NEW3D_WRAP_REPEAT : NEW3D_WRAP_REPEAT_CLAMP;
}

static void setup_material(material_t *material, const UINT32 *h)
{
   new3d_mesh_t *mesh   = &material->mesh;

   memset(mesh, 0, sizeof(*mesh));
   material->u_scale    = 0.0f;
   material->v_scale    = 0.0f;

   mesh->textured       = POLY_TEXTURED(h);
   mesh->alpha_test     = POLY_ALPHA_TEST(h);
   mesh->texture_alpha  = POLY_TEXTURE_ALPHA(h);
   mesh->trans_edge     = POLY_TRANS_EDGE(h);
   mesh->lighting       = POLY_LIGHTING(h);
   mesh->fixed_shading  = POLY_FIXED_SHADING(h) && !POLY_SMOOTH_SHADING(h);
   mesh->smooth_shading = POLY_SMOOTH_SHADING(h);
   mesh->high_priority  = POLY_HIGH_PRIORITY(h);
   mesh->second_layer   = POLY_SECOND_LAYER(h);
   mesh->layered        = POLY_LAYERED(h);
   mesh->specular       = POLY_SPECULAR(h);
   mesh->shininess      = POLY_SHININESS(h);
   mesh->specular_value = POLY_SPECULAR_VALUE(h);
   mesh->fog_intensity  = POLY_LIGHT_MODIFIER(h);
   mesh->translator_map = POLY_TRANSLATOR_MAP(h);
   mesh->no_los_return  = POLY_NO_LOS_RETURN(h);

   if (mesh->textured)
   {
      /* Smooth wrapping makes no sense with an alpha test, as its pixels are dilated */
      const bool smooth_u = POLY_SMOOTH_U(h) && !POLY_ALPHA_TEST(h);
      const bool smooth_v = POLY_SMOOTH_V(h) && !POLY_ALPHA_TEST(h);

      mesh->format        = POLY_TEX_FORMAT(h);
      /* With an alpha test formats 1 to 4 lose the 4 bits of alpha they have */
      if (mesh->alpha_test && mesh->format >= 1 && mesh->format <= 4)
         mesh->format    += 7;
      if (mesh->format == 7)
         mesh->alpha_test = false;     /* a 1 bit test, and this one has 16 levels of transparency */

      mesh->x             = (int)(32 * POLY_TILE_X(h));
      mesh->y             = (int)(32 * POLY_TILE_Y(h));
      mesh->width         = POLY_TEX_WIDTH(h);
      mesh->height        = POLY_TEX_HEIGHT(h);
      mesh->micro_texture = POLY_MICRO_TEXTURE(h);
      mesh->inverted      = POLY_TRANSLATOR_OFFSET(h) == 2;
      mesh->page          = POLY_PAGE(h);
      mesh->wrap_u        = wrap_mode(POLY_MIRROR_U(h), smooth_u);
      mesh->wrap_v        = wrap_mode(POLY_MIRROR_V(h), smooth_v);
      if (mesh->micro_texture)
      {
         mesh->micro_id      = POLY_MICRO_ID(h);
         mesh->micro_min_lod = (float)POLY_MICRO_MIN_LOD(h);
      }
      material->u_scale   = 1.0f / (float)mesh->width;
      material->v_scale   = 1.0f / (float)mesh->height;
   }

   mesh->rhi_bits =
      (mesh->textured       ? RHI_BIT_TEXTURED       : 0) |
      (mesh->micro_texture  ? RHI_BIT_MICROTEXTURE   : 0) |
      (mesh->inverted       ? RHI_BIT_INVERTED       : 0) |
      (mesh->texture_alpha  ? RHI_BIT_TEXTURE_ALPHA  : 0) |
      (mesh->alpha_test     ? RHI_BIT_ALPHA_TEST     : 0) |
      (mesh->lighting       ? RHI_BIT_LIGHTING       : 0) |
      (mesh->specular       ? RHI_BIT_SPECULAR       : 0) |
      (mesh->fixed_shading  ? RHI_BIT_FIXED_SHADING  : 0) |
      (mesh->smooth_shading ? RHI_BIT_SMOOTH_SHADING : 0) |
      (mesh->translator_map ? RHI_BIT_TRANSLATOR_MAP : 0) |
      (mesh->layered        ? RHI_BIT_LAYERED        : 0) |
      (mesh->no_los_return  ? RHI_BIT_NO_LOS         : 0) |
      (mesh->second_layer   ? RHI_BIT_SECOND_LAYER   : 0) |
      (mesh->trans_edge     ? RHI_BIT_TRANS_EDGE     : 0) |
      ((unsigned)mesh->format        << RHI_FORMAT_SHIFT)    |
      ((unsigned)mesh->wrap_u        << RHI_WRAP_U_SHIFT)    |
      ((unsigned)mesh->wrap_v        << RHI_WRAP_V_SHIFT)    |
      ((unsigned)mesh->micro_id      << RHI_MICRO_ID_SHIFT)  |
      ((unsigned)mesh->micro_min_lod << RHI_MICRO_LOD_SHIFT) |
      ((unsigned)mesh->shininess     << RHI_SHININESS_SHIFT);
}

/* The material of a polygon, -1 if there is no memory for it */
static int find_material(new3d_t *r, UINT64 key, const UINT32 *h)
{
   int index;

   if (r->num_buckets)
   {
      const unsigned bucket = (unsigned)(key % r->num_buckets);

      if (r->buckets[bucket] != BUCKET_EMPTY)
      {
         for (index = *next_of(r, r->buckets[bucket]); index >= 0; index = r->materials[index].next)
         {
            if (r->materials[index].key == key)
               return index;
            if (r->materials[index].key % r->num_buckets != bucket)
               break;
         }
      }
   }

   if (!reserve((void **)&r->materials, &r->max_materials, r->num_materials + 1, sizeof(*r->materials)))
      return -1;
   if (r->num_materials >= r->num_buckets && !grow_buckets(r))
      return -1;
   index = (int)r->num_materials++;
   r->materials[index].key = key;
   setup_material(&r->materials[index], h);
   link_material(r, index);
   return index;
}

/******************************************************************************
 Models
******************************************************************************/

/* The vertices that come with a polygon and are not shared */
static int poly_new_vertices(const UINT32 *h)
{
   static const UINT8 bits[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 };

   return POLY_NUM_VERTICES(h) - bits[POLY_SHARED(h)];
}

/* Whether a polygon lies before @end with all of its vertices */
static bool poly_in_bounds(const UINT32 *h, const UINT32 *end)
{
   if (end - h < POLY_HEADER_WORDS)
      return false;
   return end - h >= POLY_HEADER_WORDS + poly_new_vertices(h) * POLY_VERTEX_WORDS;
}

/* The polygon after another one, NULL if that was the last. There may be none
 * marked as such before the end of the memory, e.g. in games that load the GPU
 * as the boards synchronize. */
static const UINT32 *next_poly(const UINT32 *h, const UINT32 *end)
{
   if (POLY_LAST(h))
      return NULL;
   h += POLY_HEADER_WORDS + poly_new_vertices(h) * POLY_VERTEX_WORDS;
   return poly_in_bounds(h, end) ? h : NULL;
}

/* 0 to 255 */
static UINT8 poly_alpha(const UINT32 *h)
{
   UINT32 alpha = 255;

   /* The SDK clamps it to 0-32. Star Wars writes 1 in the top bit for opaque,
    * with garbage in the others. */
   if (POLY_TRANSLUCENT(h))
      alpha = (((h[6] >> 18) & 0x3F) * 255) / 32;
   if (POLY_HALF_ALPHA(h))
      alpha /= 2;
   return (UINT8)alpha;
}

/* The vertices a polygon is drawn with */
static int poly_out_vertices(const new3d_t *r, const UINT32 *h)
{
   int count;

   /* Lemans 24 and Dirt Devils have totally transparent polygons as the first
    * object of each viewport. In Dirt Devils it is parallel to the camera, so
    * it cannot be seen but breaks our depth calculation. In Lemans 24 it is a
    * sort of diamond, which never leaves a hole in translucent geometry, so
    * the hardware must skip it. */
   if (POLY_DISCARD(h) || poly_alpha(h) == 0)
      return 0;
   count = r->quads ? 4 : POLY_NUM_VERTICES(h) == 4 ? 6 : 3;
   return POLY_DOUBLE_SIDED(h) ? count * 2 : count;
}

static rhi_vertex_t *put_polygon(const new3d_t *r, rhi_vertex_t *out, const vertex_t *vertices, const face_t *face,
      int num_vertices)
{
   /* A quad with two points in the same place is a triangle in disguise, for
    * which the quad shader is not precise. It draws just the triangle when the
    * two are the last ones. */
   static const UINT8 orders[5][4] =
      { { 2, 3, 0, 0 }, { 3, 0, 1, 1 }, { 0, 1, 2, 2 }, { 1, 2, 3, 3 }, { 0, 1, 2, 3 } };
   static const UINT8 triangles[6] = { 0, 1, 2, 0, 2, 3 };
   /* RHI_VERTEX_CORNER: the side the triangles of a quad share is none of its edges */
   static const float corners[2][6] = { { 0, 1, 2, 0, 1, 2 }, { 4, 5, 6, 8, 9, 10 } };
   const UINT8 *order  = triangles;
   const float *corner = corners[0];
   int same, i, count  = 3;

   for (same = 0; num_vertices == 4 && same < 4; same++)
   {
      const float *a = vertices[same].position;
      const float *b = vertices[(same + 1) & 3].position;

      if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2])
         break;
   }
   if (r->quads)
   {
      count = 4;
      order = num_vertices == 4 ? orders[same] : orders[2];
   }
   else if (num_vertices == 4)
   {
      count  = 6;
      corner = corners[same == 4];
   }

   for (i = 0; i < count; i++, out++)
   {
      memcpy(out, &vertices[order[i]], sizeof(*vertices));
      memcpy((UINT8 *)out + sizeof(*vertices), face, sizeof(*face));
      out->position[3] = r->quads ? 1.0f : corner[i];
   }
   return out;
}

/* Decodes a polygon into the vertices of its material. @retile: its texture
 * is not that of the polygon before. */
static void decode_polygon(new3d_t *r, const UINT32 *h, material_t *material, bool retile)
{
   const polygon_t *last  = &r->polygons[r->last_polygon];
   polygon_t *poly        = &r->polygons[r->last_polygon ^ 1];
   const UINT32 *data     = h + POLY_HEADER_WORDS;
   const int num_vertices = POLY_NUM_VERTICES(h);
   const bool smooth      = POLY_SMOOTH_SHADING(h);
   const bool fixed       = POLY_FIXED_SHADING(h) && !smooth;
   const float u_scale    = POLY_UV_SCALE(h) * material->u_scale;
   const float v_scale    = POLY_UV_SCALE(h) * material->v_scale;
   face_t face;
   int i, j = 0;

   for (i = 0; i < 3; i++)
      face.normal[i] = (float)((INT32)h[1 + i] >> 8) * (float)(1.0 / 4194304.0);

   /* Shared vertices come first */
   for (i = 0; i < 4; i++)
   {
      if (!(POLY_SHARED(h) & (1u << i)))
         continue;
      poly->vertices[j]      = last->vertices[i];
      poly->tex_coords[j][0] = last->tex_coords[i][0];
      poly->tex_coords[j][1] = last->tex_coords[i][1];
      if (retile && material->mesh.textured)
      {
         poly->vertices[j].tex_coord[0] = poly->tex_coords[j][0] * u_scale;
         poly->vertices[j].tex_coord[1] = poly->tex_coords[j][1] * v_scale;
      }
      j++;
   }

   for (; j < num_vertices; j++, data += POLY_VERTEX_WORDS)
   {
      vertex_t *v     = &poly->vertices[j];

      v->position[0]  = (float)((INT32)data[0] >> 8) * r->vertex_factor;
      v->position[1]  = (float)((INT32)data[1] >> 8) * r->vertex_factor;
      v->position[2]  = (float)((INT32)data[2] >> 8) * r->vertex_factor;
      v->position[3]  = 1.0f;
      if (smooth)
      {
         v->normal[0] = BYTE_TO_FLOAT((INT8)(data[0] & 0xFF));
         v->normal[1] = BYTE_TO_FLOAT((INT8)(data[1] & 0xFF));
         v->normal[2] = BYTE_TO_FLOAT((INT8)(data[2] & 0xFF));
      }
      /* The values of fixed shading are unsigned if there is specular reflection */
      if (!fixed)
         v->fixed_shade = 0.0f;
      else if (POLY_SPECULAR(h))
         v->fixed_shade = (float)(data[0] & 0xFF) * (float)(1.0 / 255.0);
      else
         v->fixed_shade = BYTE_TO_FLOAT((INT8)(data[0] & 0xFF));

      poly->tex_coords[j][0] = (UINT16)(data[3] >> 16);
      poly->tex_coords[j][1] = (UINT16)(data[3] & 0xFFFF);
      v->tex_coord[0] = poly->tex_coords[j][0] * u_scale;
      v->tex_coord[1] = poly->tex_coords[j][1] * v_scale;
   }

   /* With flat shading the normals of shared vertices are of no use */
   if (!smooth)
   {
      for (i = 0; i < num_vertices; i++)
         memcpy(poly->vertices[i].normal, face.normal, sizeof(face.normal));
   }

   if (material->out && poly_out_vertices(r, h))
   {
      UINT32 colour   = h[4] >> 8;

      if (!POLY_RGB(h))
         colour       = r->poly_ram[(r->colour_table + POLY_COLOUR_INDEX(h)) & (POLY_RAM_WORDS - 1)];
      face.colour[0]  = (UINT8)(colour >> 16);
      face.colour[1]  = (UINT8)(colour >> 8);
      face.colour[2]  = (UINT8)colour;
      face.colour[3]  = poly_alpha(h);
      face.texture_np = POLY_TEXTURE_NP(h) * r->texture_np_factor;

      /* For lighting on both sides the back is another polygon */
      if (POLY_DOUBLE_SIDED(h))
      {
         vertex_t back[4];
         face_t back_face = face;

         memcpy(back, poly->vertices, sizeof(back[0]) * (size_t)num_vertices);
         for (j = 0; j < 3; j++)
         {
            back_face.normal[j] = -face.normal[j];
            for (i = 0; i < num_vertices; i++)
               back[i].normal[j] = -back[i].normal[j];
         }
         material->out = put_polygon(r, material->out, back, &back_face, num_vertices);
      }
      material->out = put_polygon(r, material->out, poly->vertices, &face, num_vertices);
   }

   /* A triangle leaves the fourth vertex of the one before */
   if (num_vertices == 3)
   {
      poly->vertices[3]      = last->vertices[3];
      poly->tex_coords[3][0] = last->tex_coords[3][0];
      poly->tex_coords[3][1] = last->tex_coords[3][1];
   }
   r->last_polygon ^= 1;
}

/* Gives the meshes of a model their place among the vertices */
static bool place_vertices(new3d_t *r, enum place place)
{
   unsigned total = 0;
   int i;

   for (i = 0; i < (int)r->num_materials; i++)
      total += (unsigned)r->materials[i].mesh.num_vertices;

   if (place != PLACE_RAM)
   {
      staging_t *staging = place == PLACE_ROM ? &r->rom_staging : &r->kept_staging;
      const int first    = place == PLACE_ROM ? r->num_rom_vertices : FIRST_KEPT + r->num_kept_vertices;

      /* One that does not fit is missing. The others of this frame are not in its way. */
      if (place == PLACE_ROM && r->num_rom_vertices + (int)(staging->count + total) >= (r->no_keeping ? RHI_ROM_VERTS : FIRST_KEPT))
         return false;
      if (!reserve((void **)&staging->vertices, &staging->max, staging->count + total, sizeof(*staging->vertices)))
         return false;
      for (i = r->first_material; i >= 0; i = r->materials[i].next)
      {
         material_t *material         = &r->materials[i];

         material->mesh.first_vertex  = first + (int)staging->count;
         material->out                = staging->vertices + staging->count;
         staging->count              += (unsigned)material->mesh.num_vertices;
      }
      return true;
   }

   if (r->rhi && !r->ram_map)
      return false;
   /* Once some are staged the rest has to follow, for them to stay together */
   if (!r->ram_map || r->num_ram_staged || (int)total > r->ram_map_size - r->num_ram_vertices)
   {
      if (total > RHI_RAM_VERTS)
         total = RHI_RAM_VERTS;
      if (!reserve((void **)&r->ram_staging, &r->max_ram_staged, r->num_ram_staged + total, sizeof(*r->ram_staging)))
         return false;
   }
   for (i = r->first_material; i >= 0; i = r->materials[i].next)
   {
      material_t *material = &r->materials[i];
      const int count      = material->mesh.num_vertices;

      material->out        = NULL;
      if (count > RHI_RAM_VERTS - r->num_ram_vertices)
      {
         material->mesh.num_vertices = 0;    /* no room left in this frame */
         continue;
      }
      if (r->ram_map && !r->num_ram_staged && count <= r->ram_map_size - r->num_ram_vertices)
         material->out      = r->ram_map + r->num_ram_vertices;
      else
      {
         material->out      = r->ram_staging + r->num_ram_staged;
         r->num_ram_staged += (unsigned)count;
      }
      material->mesh.first_vertex = RHI_ROM_VERTS + r->ram_half * RHI_RAM_VERTS + r->num_ram_vertices;
      r->num_ram_vertices += count;
   }
   return true;
}

/* Decodes a model into meshes */
static void decode_model(new3d_t *r, new3d_model_t *model, const UINT32 *data, const UINT32 *end, enum place place)
{
   UINT64 last_key    = ~(UINT64)0;    /* no polygon has it */
   unsigned num_polys = 0;
   int last_material  = -1;
   const UINT32 *h;
   new3d_mesh_t *meshes;
   unsigned i;
   int m;

   r->num_decoded     = 0;
   r->is_missing      = false;
   if (!poly_in_bounds(data, end))
      return;

   /* First the materials, and how many vertices there are of each */
   r->num_materials  = 0;
   r->num_buckets    = 0;
   r->first_material = -1;
   for (h = data; h && h[6]; h = next_poly(h, end))
   {
      const UINT64 key = material_key(h);

      if (key != last_key)
      {
         if ((last_material = find_material(r, key, h)) < 0)
            return;
         last_key = key;
      }
      if (!reserve((void **)&r->poly_materials, &r->max_poly_materials, num_polys + 1, sizeof(*r->poly_materials)))
         return;
      r->poly_materials[num_polys++] = (unsigned)last_material;
      r->materials[last_material].mesh.num_vertices += poly_out_vertices(r, h);
   }
   if (!num_polys)
      return;
   for (i = 0; i < r->num_materials; i++)
      r->num_decoded += r->materials[i].mesh.num_vertices;

   /* That tells where each goes */
   meshes = mesh_pool_alloc(place == PLACE_RAM ? &r->ram_meshes : place == PLACE_ROM ? &r->rom_meshes : &r->kept_meshes,
         r->num_materials);
   if (!meshes || !place_vertices(r, place))
   {
      /* Decode the polygons even so, for the vertices the next model may share */
      r->is_missing = true;
      for (i = 0; i < r->num_materials; i++)
      {
         r->materials[i].mesh.num_vertices = 0;
         r->materials[i].out               = NULL;
      }
   }
   model->meshes = meshes;
   for (m = r->first_material; m >= 0; m = r->materials[m].next)
   {
      if (r->materials[m].mesh.num_vertices)
         meshes[model->num_meshes++] = r->materials[m].mesh;
   }

   /* Then the polygons */
   last_material = -1;
   for (h = data, i = 0; i < num_polys; h = next_poly(h, end), i++)
   {
      const int material = (int)r->poly_materials[i];

      decode_polygon(r, h, &r->materials[material], material != last_material);
      last_material = material;
   }
}

/* Whether a model takes colours from the table in RAM, and so may change */
static bool uses_colour_table(const UINT32 *h, const UINT32 *end)
{
   if (!poly_in_bounds(h, end))
      return false;
   for (; h; h = next_poly(h, end))
   {
      if (!POLY_RGB(h))
         return true;
   }
   return false;
}

/* The slot of a model in ROM: its own or, if there is none, an empty one */
static rom_model_t *rom_model_slot(rom_model_t *models, unsigned size, UINT32 address)
{
   unsigned slot = (address * 2654435761u) >> 7;

   for (;; slot++)
   {
      rom_model_t *model = &models[slot & (size - 1)];

      if (model->address == address || !model->address)
         return model;
   }
}

/* Each only counts once in a frame */
static void see_rom_model(new3d_t *r, rom_model_t *known)
{
   if (known->drawn == r->frame)
      return;
   known->drawn           = r->frame;
   if (known->missing)
      r->num_rom_missing += known->num_vertices;
   else
      r->num_rom_drawn   += known->num_vertices;
}

/* Keeps a model that has just been decoded, or that it is missing */
static void add_rom_model(new3d_t *r, UINT32 address, const new3d_model_t *model)
{
   rom_model_t *slot;

   if (r->num_rom_models * 2 >= r->rom_models_size)
   {
      const unsigned size = r->rom_models_size ? r->rom_models_size * 2 : ROM_MODELS;
      rom_model_t *models = (rom_model_t *)calloc(size, sizeof(*models));
      unsigned i;

      if (!models)
         return;     /* it is decoded again when next seen */
      for (i = 0; i < r->rom_models_size; i++)
      {
         if (r->rom_models[i].address)
            *rom_model_slot(models, size, r->rom_models[i].address) = r->rom_models[i];
      }
      free(r->rom_models);
      r->rom_models      = models;
      r->rom_models_size = size;
   }

   slot               = rom_model_slot(r->rom_models, r->rom_models_size, address);
   if (!slot->address)
      r->num_rom_models++;
   slot->address      = address;
   slot->meshes       = model->meshes;
   slot->num_meshes   = model->num_meshes;
   slot->num_vertices = r->num_decoded;
   slot->missing      = r->is_missing ? r->room : 0;
   slot->drawn        = 0;
   see_rom_model(r, slot);
}

/* The slot of a model in RAM, which is an empty one if @key is not in it. NULL if there is none left. */
static ram_model_t *ram_model_slot(new3d_t *r, UINT32 address)
{
   const UINT32 key = address + 1;
   unsigned slot    = (key * 2654435761u) >> 7;

   if (!r->ram_models || !r->ram_words)
      return NULL;
   for (;; slot++)
   {
      ram_model_t *known = &r->ram_models[slot & (RAM_MODELS - 1)];

      if (known->key == key)
         return known;
      if (!known->key)
         return r->num_ram_models < MAX_RAM_MODELS && r->num_ram_words < MAX_RAM_WORDS ? known : NULL;
   }
}

/* Forgets all models in RAM, and that any are kept */
static void drop_ram_models(new3d_t *r)
{
   if (r->num_ram_models)
      memset(r->ram_models, 0, RAM_MODELS * sizeof(*r->ram_models));
   mesh_pool_rewind(&r->kept_meshes);
   r->num_ram_models    = 0;
   r->num_ram_words     = 0;
   r->num_kept_vertices = 0;
   r->kept_overflow     = false;
}

/* Room for the copy of a model: what it has already, or a new place with some more. What it had is lost until all are dropped,
 * which is as soon as there is no more. */
static bool reserve_words(new3d_t *r, ram_model_t *known, unsigned needed)
{
   unsigned size = known->capacity ? known->capacity : 64;

   if (needed <= known->capacity)
      return true;
   while (size < needed)
      size          *= 2;
   if (size > MAX_RAM_WORDS - r->num_ram_words)
   {
      r->num_ram_words = MAX_RAM_WORDS;
      return false;
   }
   known->source     = r->ram_words + r->num_ram_words;
   known->capacity   = size;
   r->num_ram_words += size;
   return true;
}

/* What the decoding of a model depends on. False if there is nothing to it, or no memory. */
static bool study_model(new3d_t *r, ram_model_t *known, const UINT32 *data, const UINT32 *end)
{
   const UINT32 *h, *stop = NULL;
   UINT32 *index;

   known->num_colours  = 0;
   known->num_vertices = 0;
   known->num_words    = 0;
   known->has_quad     = false;
   known->complete     = !POLY_SHARED(data);
   for (h = data; h && h[6]; h = next_poly(h, end))
   {
      /* The fourth vertex is that of the last quad */
      if ((POLY_SHARED(h) & 8) && !known->has_quad)
         known->complete = false;
      if (POLY_NUM_VERTICES(h) == 4)
         known->has_quad = true;
      if (!POLY_RGB(h))
         known->num_colours++;
      known->num_vertices += poly_out_vertices(r, h);
      stop                 = h + POLY_HEADER_WORDS + poly_new_vertices(h) * POLY_VERTEX_WORDS;
      if (!POLY_LAST(h))      /* the header after it says whether it goes on */
         stop = end - stop > POLY_HEADER_WORDS ? stop + POLY_HEADER_WORDS : end;
   }
   if (!stop)
      return false;

   if (!reserve_words(r, known, (unsigned)(stop - data) + 2 * known->num_colours))
      return false;
   known->num_words  = (unsigned)(stop - data);
   memcpy(known->source, data, known->num_words * sizeof(UINT32));
   index = known->source + known->num_words;
   for (h = data; known->num_colours && h && h[6]; h = next_poly(h, end))
   {
      if (POLY_RGB(h))
         continue;
      index[known->num_colours] = r->poly_ram[(r->colour_table + POLY_COLOUR_INDEX(h)) & (POLY_RAM_WORDS - 1)];
      *index++                  = POLY_COLOUR_INDEX(h);
   }
   return true;
}

/* Whether a model is as it was when it was studied */
static bool is_same_model(const new3d_t *r, const ram_model_t *known, const UINT32 *data, bool in_rom)
{
   const UINT32 *index   = known->source + known->num_words;
   const UINT32 *colours = index + known->num_colours;
   unsigned i;

   if (!known->num_words)
      return false;
   if (!in_rom && known->checked != r->frame && memcmp(known->source, data, known->num_words * sizeof(UINT32)))
      return false;
   for (i = 0; i < known->num_colours; i++)
   {
      if (r->poly_ram[(r->colour_table + index[i]) & (POLY_RAM_WORDS - 1)] != colours[i])
         return false;
   }
   return true;
}

static void draw_ram_model(new3d_t *r, new3d_model_t *model, UINT32 address, const UINT32 *data, const UINT32 *end)
{
   ram_model_t *known = poly_in_bounds(data, end) ? ram_model_slot(r, address) : NULL;
   polygon_t *last    = &r->polygons[r->last_polygon];
   enum place place   = PLACE_RAM;
   bool same;

   if (!known)
   {
      decode_model(r, model, data, end, PLACE_RAM);
      return;
   }
   if (!known->key)
   {
      known->key    = address + 1;
      known->needed = 4;
      r->num_ram_models++;
   }

   same = is_same_model(r, known, data, address >= POLY_RAM_WORDS);
   if (!same || (!known->complete && memcmp(&known->before, last, sizeof(*last))))
   {
      /* One that does not stay the same for long is not worth it */
      if (known->kept && known->needed < 64)
         known->needed *= 2;
      known->kept    = false;
      known->decoded = 0;
      known->same    = 0;
      if (!same && !study_model(r, known, data, end))
      {
         known->num_words = 0;
         decode_model(r, model, data, end, PLACE_RAM);
         return;
      }
   }
   else if (known->kept || known->decoded == r->frame)
   {
      if (known->kept && known->checked != r->frame)
         r->num_kept_drawn += known->num_vertices;
      known->checked    = r->frame;
      model->meshes     = known->meshes;
      model->num_meshes = known->num_meshes;
      /* As if it had been decoded. Without a quad the fourth vertex is still that from before. */
      if (known->has_quad)
         *last = known->last;
      else
      {
         memcpy(last->vertices, known->last.vertices, 3 * sizeof(last->vertices[0]));
         memcpy(last->tex_coords, known->last.tex_coords, 3 * sizeof(last->tex_coords[0]));
      }
      return;
   }
   else if (known->checked != r->frame && ++known->same >= known->needed && !r->no_keeping)
   {
      if (r->num_kept_vertices + (int)r->kept_staging.count + known->num_vertices <= KEPT_VERTS)
         place = PLACE_KEPT;
      else
         r->kept_overflow = true;
   }

   known->checked    = r->frame;
   known->before     = *last;
   decode_model(r, model, data, end, place);
   known->meshes     = model->meshes;
   known->num_meshes = model->num_meshes;
   known->last       = r->polygons[r->last_polygon];
   if (known->num_vertices && !model->num_meshes)     /* there was no memory or room for it */
      return;
   known->decoded    = r->frame;
   if (place == PLACE_KEPT)
   {
      known->kept        = true;
      r->num_kept_drawn += known->num_vertices;
   }
}

/* Adds a model to the viewport */
static void draw_model(new3d_t *r, UINT32 address)
{
   const UINT32 *data = model_address(r, address);
   const UINT32 *end  = address < POLY_RAM_WORDS ? r->poly_ram + POLY_RAM_WORDS : r->vrom + VROM_WORDS;
   new3d_model_t *model;

   if (!reserve((void **)&r->models, &r->max_models, r->num_models + 1, sizeof(*r->models)))
      return;
   model             = &r->models[r->num_models++];
   r->nodes[r->num_nodes - 1].num_models++;

   model->meshes     = NULL;
   model->num_meshes = 0;
   model->texture_x  = r->attributes.texture_x;
   model->texture_y  = r->attributes.texture_y;
   model->page       = r->attributes.page;
   model->scale      = r->attributes.scale;
   model->alpha      = r->attributes.alpha;
   mat4_copy(model->matrix, r->matrix);

   if (address >= POLY_RAM_WORDS)
   {
      if (r->rom_models_size)
      {
         rom_model_t *known = rom_model_slot(r->rom_models, r->rom_models_size, address);

         if (known->address && (!known->missing || known->missing == r->room))
         {
            see_rom_model(r, known);
            model->meshes     = known->meshes;
            model->num_meshes = known->num_meshes;
            return;
         }
      }
      if (!uses_colour_table(data, end))
      {
         decode_model(r, model, data, end, PLACE_ROM);
         add_rom_model(r, address, model);
         return;
      }
   }
   draw_ram_model(r, model, address, data, end);
}

/******************************************************************************
 Matrices
******************************************************************************/

/* Column-major (OpenGL) index of a row and column */
#define CM(row, column) ((column) * 4 + (row))

/* Multiplies the modelview matrix by one of the Real3D's, a 12-bit number
 * relative to the base */
static void mult_matrix(new3d_t *r, UINT32 number)
{
   const float *src;
   float m[16];
   int row;

   if (!r->matrix_base)       /* LA Machineguns */
      return;
   src = r->matrix_base + number * 12;
   for (row = 0; row < 3; row++)
   {
      m[CM(row, 0)] = src[3 + row * 3];
      m[CM(row, 1)] = src[4 + row * 3];
      m[CM(row, 2)] = src[5 + row * 3];
      m[CM(row, 3)] = src[row];
   }
   m[CM(3, 0)] = 0.0f;
   m[CM(3, 1)] = 0.0f;
   m[CM(3, 2)] = 0.0f;
   m[CM(3, 3)] = 1.0f;
   mat4_mult(r->matrix, m);
}

/*
 * Starts the modelview matrix (model space to view space) of a viewport.
 * These are the last transforms to be applied before projection.
 *
 * Model 3 games tend to define the following unusual base matrix:
 *
 *    0  0 -1  0
 *    1  0  0  0
 *    0 -1  0  0
 *    0  0  0  1
 *
 * When this is multiplied by a column vector, the output is -Z, X, -Y, 1.
 *
 * The theory is that the Real3D accepts vectors in Z, X, Y order. The games
 * store everything as X, Y, Z and perform the translation at the end. The
 * Real3D also has Y and Z coordinates opposite of the OpenGL convention.
 */
static void init_matrix(new3d_t *r, UINT32 base_address)
{
   /* Converts vectors back from that order and into OpenGL's view space (-Y, -Z) */
   static const float order[16] = {
      0.0f,  0.0f, -1.0f, 0.0f,
      1.0f,  0.0f,  0.0f, 0.0f,
      0.0f, -1.0f,  0.0f, 0.0f,
      0.0f,  0.0f,  0.0f, 1.0f
   };

   mat4_copy(r->matrix, order);
   r->matrix_base = (const float *)culling_address(r, base_address);
   mult_matrix(r, 0);         /* the coordinate system */

   mat4_copy(r->coordinate_system, r->matrix);
   r->coordinate_system[12] = r->coordinate_system[13] = r->coordinate_system[14] = 0.0f;
   r->coordinate_system[15] = 1.0f;
}

/* Sets the rotation back to that of the viewport, keeping position and scale */
static void reset_matrix(new3d_t *r)
{
   const float *from = r->matrix;
   float m[16];
   int row, column;

   /* The transpose of the 3x3 part inverts the rotation. Its columns are
    * normalized, as the scale would otherwise be applied twice. */
   for (column = 0; column < 3; column++)
   {
      const float x      = from[CM(column, 0)];
      const float y      = from[CM(column, 1)];
      const float z      = from[CM(column, 2)];
      const float length = (float)sqrt(x * x + y * y + z * z);

      m[CM(0, column)]   = x / length;
      m[CM(1, column)]   = y / length;
      m[CM(2, column)]   = z / length;
   }
   for (row = 0; row < 3; row++)
   {
      m[CM(row, 3)] = 0.0f;
      m[CM(3, row)] = 0.0f;
   }
   m[CM(3, 3)] = 1.0f;

   mat4_mult(r->matrix, m);
   mat4_mult(r->matrix, r->coordinate_system);
}

/******************************************************************************
 The scene

 Culling nodes:

 0x00:   x------- -------- -------- --------    Is UF ref
     -x------ -------- -------- --------    Is 3D model
     --x----- -------- -------- --------    Is point
     ---x---- -------- -------- --------    Is point ref
     ----x--- -------- -------- --------    Is animation
     -----x-- -------- -------- --------    Is billboard
     ------x- -------- -------- --------    Child is billboard
     -------x -------- -------- --------    Extra child pointer needed
     -------- xxxxx--- -------- --------    Spare (unknown if used)
     -------- -----xxx xxxxxx-- --------    Node ID
     -------- -------- ------x- --------    Discard 1
     -------- -------- -------x --------    Discard 2

     -------- -------- -------- x-------    Reset matrix
     -------- -------- -------- -x------    Use child pointer
     -------- -------- -------- --x-----    Use sibling pointer
     -------- -------- -------- ---x----    No matrix
     -------- -------- -------- ----x---    Indirect child
     -------- -------- -------- -----x--    Valid color table
     -------- -------- -------- ------xx    Node type(0 = viewport, 1 = root node, 2 = culling node)

 0x01, 0x02 only present on Step 1.5+

 0x01:   xxxxxxxx xxxxxxxx xxxxxxxx xxxxxx--    Model scale (float32) last 2 bits are control words
     -------- -------- -------- ------x- Disable culling
     -------- -------- -------- -------x    Valid model scale

 0x02 :    -------- -------- x------- --------    Texture replace
     -------- -------- -x------ --------    Switch bank
     -------- -------- --xxxxxx x-------    X offset
     -------- -------- -------- -xxxxxxx    Y offset

 0x03 :    xxxxxxxx xxxxx--- -------- --------    Color table address 1
     -------- -----xxx xxxx---- --------    LOD table pointer
     -------- -------- ----xxxx xxxxxxxx    Node matrix

 0x04:   Translation X coordinate
 0x05:   Translation Y coordinate
 0x06:   Translation Z coordinate

 0x07:   xxxx---- -------- -------- -------- Color table address 2
     -----x-- -------- -------- -------- Sibling table
     ------x- -------- -------- -------- Point
     -------x -------- -------- -------- Leaf node
     -------- xxxxxxxx xxxxxxxx xxxxxxxx Child pointer

 0x08:   xxxxxxx- -------- -------- -------- Color table address 3
     -------x -------- -------- -------- Null sibling
     -------- xxxxxxxx xxxxxxxx xxxxxxxx Sibling pointer

 0x09:   xxxxxxxx xxxxxxxx -------- -------- Blend radius
     -------- -------- xxxxxxxx xxxxxxxx Culling radius
******************************************************************************/

static void descend_nodes(new3d_t *r, UINT32 address);

/* Follows a pointer whose type is in its upper 8 bits */
static void descend_pointer(new3d_t *r, UINT32 pointer)
{
   const UINT32 address = pointer & 0x00FFFFFF;

   if (!address)
      return;
   switch ((pointer >> 24) & 5)
   {
      case 0:
         descend_nodes(r, address);
         break;
      case 1:
         draw_model(r, address);
         break;
      case 4:
      {
         const UINT32 *list = culling_address(r, address);
         const UINT32 end   = address >= 0x800000 ? 0x800000 + CULLING_RAM_HI_WORDS : CULLING_RAM_LO_WORDS;
         UINT32 i;

         if (!list)
            break;
         /* Empty slots do not end a list. One without an end goes on until that of the RAM. */
         for (i = 0; i < end - address; i++)
         {
            if (!(list[i] & 0x01000000))
               descend_nodes(r, list[i] & 0x00FFFFFF);
            if (list[i] & 0x02000000)
               break;
         }
         break;
      }
      default:
         break;
   }
}

/* Draws the level of detail of an LOD node that @scale asks for, and blends
 * over to the next one. @lods: the node's table, if it has one. */
static void descend_lods(new3d_t *r, UINT32 pointer, const lod_t *lods, float scale)
{
   const UINT32 *children = culling_address(r, pointer);
   const float alpha      = r->attributes.alpha;
   float level_alpha;
   int level, i;

   if (!children)
      return;
   for (level = 0; level < LODS_PER_TABLE - 1; level++)
   {
      if ((!lods || scale >= lods[level].delete_size) && (children[level] & 0x01000000))
         break;
   }

   level_alpha    = 1.0f;
   if (lods)
      level_alpha = clamp(lods[level].blend_factor * (scale - lods[level].delete_size), 0.0f, 1.0f);
   if (level_alpha > (float)(31.0 / 32.0))       /* the shader discards what has less than 1/32 of alpha */
      level_alpha = 1.0f;
   else if (level_alpha < (float)(1.0 / 32.0))
      level_alpha = 0.0f;

   for (i = 0; i < 2 && level + i < LODS_PER_TABLE; i++)
   {
      /* A node's alpha is multiplied by that of its parent */
      r->attributes.alpha = i == 0 ? alpha * level_alpha : (1.0f - level_alpha) * alpha;
      if (pointer & 0x01000000)
         draw_model(r, children[level + i] & 0x00FFFFFF);
      else
         descend_nodes(r, children[level + i] & 0x00FFFFFF);
      if (!(level_alpha < 1.0f))
         break;
   }
}

/* Words 3 and higher of one, by their numbers on step 1.5+ */
#define NODE_WORD(n) node[(n) - r->node_offset]

/* Draws what is below a culling node */
static void descend_node(new3d_t *r, const UINT32 *node)
{
   const UINT32 child           = NODE_WORD(7) & 0x7FFFFFF;      /* without colour table bits */
   const UINT32 matrix          = NODE_WORD(3) & 0xFFF;
   const unsigned table         = (NODE_WORD(3) >> 12) & 0x7F;
   /* 0x7F is for no table. The PRO-1000 API uses it for point light billboards
    * (nodes that reset the matrix); the table it would index is past the
    * configured ones and holds whatever memory follows. */
   const lod_t *lods            = table == 0x7F || !r->lod_tables ? NULL : r->lod_tables + table * LODS_PER_TABLE;
   const node_attributes_t saved_attributes = r->attributes;
   float saved_matrix[16];
   float x, y, z, radius, scale;
   bool outside;

   if (node[0] & 0x04)
      r->colour_table = ((NODE_WORD(3) >> 19) | ((NODE_WORD(7) >> 28) << 13) | ((NODE_WORD(8) >> 25) << 17)) & (POLY_RAM_WORDS - 1);

   if (!r->node_offset)       /* step 1.5+ */
   {
      if (node[1] & 1)
         r->attributes.scale      = float_of(node[1] & ~3u);
      if (node[1] & 2)
         r->attributes.no_culling = true;
      if (node[2] & 0x8000)
      {
         r->attributes.texture_x  = (int)(32 * ((node[2] >> 7) & 0x3F));
         r->attributes.texture_y  = (int)(32 * (node[2] & 0x1F));
         r->attributes.page       = (int)((node[2] >> 14) & 1);
      }
   }

   mat4_copy(saved_matrix, r->matrix);
   if (node[0] & 0x10)
      mat4_translate(r->matrix, float_of(NODE_WORD(4)), float_of(NODE_WORD(5)), float_of(NODE_WORD(6)));
   else if (matrix)
      mult_matrix(r, matrix);
   if (node[0] & 0x80)
      reset_matrix(r);

   x       = r->matrix[12];
   y       = r->matrix[13];
   z       = r->matrix[14];
   radius  = float_of_half(NODE_WORD(9) & 0xFFFF) * r->attributes.scale;
   outside = z * r->planes.left_z   - x * r->planes.left_x  * r->planes.correction > radius
          || z * r->planes.top_z    + y * r->planes.top_y    > radius
          || z * r->planes.right_z  - x * r->planes.right_x * r->planes.correction > radius
          || z * r->planes.bottom_z + y * r->planes.bottom_y > radius;

   /* How large the node is on the screen */
   if (r->attributes.no_culling || !lods)
      scale = FLT_MAX;
   else
      scale = clamp(float_of_half(NODE_WORD(9) >> 16) * r->attributes.scale
            / (float)sqrt((double)x * x + (double)y * y + (double)z * z), 0.0f, FLT_MAX);

   if (r->attributes.no_culling || (!outside && (!lods || scale >= lods[3].delete_size)))
   {
      if (node[0] & 0x08)
         descend_lods(r, child, lods, scale);
      else
      {
         if (lods)
            r->attributes.alpha *= clamp(lods[3].blend_factor * (scale - lods[3].delete_size), 0.0f, 1.0f);
         descend_pointer(r, child);
      }
   }

   mat4_copy(r->matrix, saved_matrix);
   r->attributes = saved_attributes;
}

/* Draws a culling node and its siblings, the last of them first */
static void descend_nodes(new3d_t *r, UINT32 address)
{
   const unsigned first = r->num_siblings;
   UINT32 seen          = address;        /* one on the way, to notice when siblings go round */
   unsigned steps = 0, turn = 1;

   if (r->depth >= MAX_NODE_DEPTH)
      return;

   for (;;)
   {
      const UINT32 *node = culling_address(r, address);
      UINT32 sibling;

      if (!node
            || (node[0] & 3) == 0             /* a viewport */
            || (node[0] & 0x300) == 0x300)    /* completely invisible */
         break;
      if (!reserve((void **)&r->siblings, &r->max_siblings, r->num_siblings + 1, sizeof(*r->siblings)))
         break;
      r->siblings[r->num_siblings++] = address;

      /* A node with a valid colour table (node[0] & 7 == 6) has no sibling
       * unless it is a point ref (bit 28). Model 3 Step 2.x games leave junk
       * there: self references, back links to earlier slots and stale links
       * from reused root nodes (Harley, Ski Champ, ECA, Ocean Hunter;
       * following them loops or draws objects twice). PRO-1000 point light
       * chains (w0 = 10000016) link through it.
       * Tested: VF3, Scud, Lost World, Le Mans 24, Sega Rally 2, Harley, Ski
       * Champ, Spikeout, ECA, Ocean Hunter (no colour table node with bit 28
       * set), and every PRO-1000 demo (all 82 such nodes are point refs). */
      if ((node[0] & 7) == 6 && !(node[0] & 0x10000000))
         break;
      sibling = NODE_WORD(8) & 0x1FFFFFF;
      if (!sibling || (sibling & 0x1000000) || sibling == seen)
         break;
      if (++steps == turn)
      {
         seen  = sibling;
         steps = 0;
         turn *= 2;
      }
      address = sibling;
   }

   r->depth++;
   while (r->num_siblings > first)
      descend_node(r, culling_address(r, r->siblings[--r->num_siblings]));
   r->depth--;
}

/* Where a viewport is on the display, and its projection */
static void setup_projection(new3d_t *r, new3d_viewport_t *vp, const UINT32 *words)
{
   const float x      = (float)(words[0x1A] & 0xFFFF) * (float)(1.0 / 16.0);  /* 12.4 fixed point */
   const float y      = (float)(words[0x1A] >> 16)    * (float)(1.0 / 16.0);
   const float width  = (float)(words[0x14] & 0xFFFF) * (float)(1.0 / 4.0);   /* 14.2 */
   const float height = (float)(words[0x14] >> 16)    * (float)(1.0 / 4.0);
   const float cv     = float_of(words[0x8]);   /* 1 / (left - right) */
   const float cw     = float_of(words[0x9]);   /* 1 / (top - bottom) */
   const float io     = float_of(words[0xA]);   /* top / bottom (ratio), about */
   const float jo     = float_of(words[0xB]);   /* left / right (ratio) */
   float left         = (0.0f - jo) / cv;
   float right        = (1.0f - jo) / cv;
   const float bottom = -(1.0f - io) / cw;
   const float top    = -(0.0f - io) / cw;

   vp->rect.y         = (int)r->y_offset + (int)((384.0f - (y + height)) * r->y_ratio);
   vp->rect.height    = (int)(height * r->y_ratio);

   if (r->wide_screen && x == 0.0f && width >= 495.0f && y == 0.0f && height >= 383.0f)
   {
      /* The view of one that covers the screen grows by what the display is
       * wider: 16:9 over 4:3. The 496x384 of the Model 3 always fill the
       * whole height of it. */
      const float correction = (16.0f / 9.0f) / (4.0f / 3.0f);

      r->planes.correction   = 1.0f / correction;
      vp->rect.x             = 0;
      vp->rect.width         = (int)r->total_x_res;
      left                  *= correction;
      right                 *= correction;
   }
   else
   {
      r->planes.correction   = 1.0f;
      vp->rect.x             = (int)r->x_offset + (int)(x * r->x_ratio);
      vp->rect.width         = (int)(width * r->x_ratio);
   }
   mat4_frustum_rz(vp->projection, left, right, bottom, top, NEAR_PLANE);
}

static void set_colour(float *colour, UINT32 rgb1)
{
   colour[0] = (rgb1 & 4) ? 1.0f : 0.0f;
   colour[1] = (rgb1 & 2) ? 1.0f : 0.0f;
   colour[2] = (rgb1 & 1) ? 1.0f : 0.0f;
}

#define BYTE_OF(word, shift) ((float)(((word) >> (shift)) & 0xFF) * (float)(1.0 / 255.0))

static void setup_viewport(new3d_t *r, new3d_viewport_t *vp, const UINT32 *words)
{
   float intensity       = float_of(words[0x07]);
   float width           = (float)(words[0x1E] >> 16);
   float height          = (float)(words[0x1D] >> 16);

   vp->priority          = (int)((words[0] >> 3) & 3);
   vp->cota              = float_of(words[0x3]);
   setup_projection(r, vp, words);

   /* Clipping planes */
   r->planes.left_z      = float_of(words[0x0C]);
   r->planes.left_x      = float_of(words[0x0D]);
   r->planes.top_z       = float_of(words[0x0E]);
   r->planes.top_y       = float_of(words[0x0F]);
   r->planes.right_z     = float_of(words[0x10]);
   r->planes.right_x     = float_of(words[0x11]);
   r->planes.bottom_z    = float_of(words[0x12]);
   r->planes.bottom_y    = float_of(words[0x13]);

   /* Lighting. The sun vector points toward the sun, and is converted to
    * OpenGL's coordinate system. */
   vp->sun_vector[0]     =  float_of(words[0x05]);
   vp->sun_vector[1]     = -float_of(words[0x06]);
   vp->sun_vector[2]     = -float_of(words[0x04]);
   if (1.0f < intensity)
      intensity          = 1.0f;
   vp->sun_intensity     = 0.0f < intensity ? intensity : 0.0f;
   vp->ambient_intensity = BYTE_OF(words[0x24], 8);
   vp->sun_clamp         = retro_atomic_load_acquire_int(&r->sun_clamp) != 0;
   vp->intensity_clamp   = r->step == 0x10;     /* just step 1.0? */
   vp->step              = r->step;

   /* Spotlight: its place and size (13.3 fixed point and 16-bit) are in terms
    * of the physical resolution, from the top */
   if (width < 1.0f)
      width              = 1.0f;
   if (height < 1.0f)
      height             = 1.0f;
   vp->spot_ellipse[0]   = (float)(INT16)(words[0x1E] & 0xFFFF) * (float)(1.0 / 8.0);
   vp->spot_ellipse[1]   = 384.0f - (float)(INT16)(words[0x1D] & 0xFFFF) * (float)(1.0 / 8.0);
   vp->spot_ellipse[0]   = vp->spot_ellipse[0] * r->x_ratio + (float)r->x_offset;
   vp->spot_ellipse[1]   = vp->spot_ellipse[1] * r->y_ratio + (float)r->y_offset;
   vp->spot_ellipse[2]   = (float)floor(2047.0f / width + 0.5) * r->x_ratio;
   vp->spot_ellipse[3]   = (float)floor(2047.0f / height + 0.5) * r->y_ratio;
   vp->spot_range[0]     = 1.0f / float_of(words[0x21]);    /* start */
   vp->spot_range[1]     = float_of(words[0x1F]);           /* extent */
   set_colour(vp->spot_colour, words[0x20] >> 11);
   set_colour(vp->spot_fog_colour, words[0x20] >> 8);

   /* Line of sight position (12.4), y from the top */
   vp->los_x             = (int)((float)(words[0x1C] & 0xFFFF) / 16.0f + 0.5f);
   vp->los_y             = (int)((float)(words[0x1C] >> 16) / 16.0f + 0.5f);

   /* Fog. Ocean Hunter has negative densities, which look the same. A range
    * that ends where it starts has 99999 to disable the fog. */
   vp->fog_colour[0]     = BYTE_OF(words[0x22], 16);
   vp->fog_colour[1]     = BYTE_OF(words[0x22], 8);
   vp->fog_colour[2]     = BYTE_OF(words[0x22], 0);
   vp->fog_density       = (float)fabs(float_of(words[0x23]));
   if (!(vp->fog_density < 99999.0f))
      vp->fog_density    = 0.0f;
   vp->fog_start         = (float)(INT16)(words[0x25] & 0xFFFF) * (float)(1.0 / 255.0);
   vp->fog_attenuation   = BYTE_OF(words[0x24], 16);
   vp->fog_ambient       = BYTE_OF(words[0x25], 16);
   vp->scroll_fog        = BYTE_OF(words[0x20], 0);
   vp->scroll_attenuation = BYTE_OF(words[0x24], 0);
}

/* Walks the scene, from the first viewport on */
static void build_scene(new3d_t *r)
{
   UINT32 address = 0x800000;

   while ((address & 0x00FFFFFF) && r->num_nodes < MAX_VIEWPORTS)
   {
      const UINT32 *words = culling_address(r, address);
      UINT32 tables;
      node_t *node;

      if (!words || !reserve((void **)&r->nodes, &r->max_nodes, r->num_nodes + 1, sizeof(*r->nodes)))
         return;
      node              = &r->nodes[r->num_nodes++];
      node->first_model = r->num_models;
      node->num_models  = 0;
      setup_viewport(r, &node->viewport, words);

      tables                  = words[0x17] & 0xFFFFFF;
      r->lod_tables           = culling_address(r, tables + LOD_TABLES_WORDS - 1)
         ? (const lod_t *)culling_address(r, tables) : NULL;
      r->attributes.texture_x = 0;
      r->attributes.texture_y = 0;
      r->attributes.page      = 0;
      r->attributes.scale     = 1.0f;
      r->attributes.alpha     = 1.0f;
      r->attributes.no_culling = false;
      init_matrix(r, words[0x16] & 0xFFFFFF);

      if (!(words[0] & 0x20))    /* enabled */
         descend_pointer(r, words[2]);
      address = words[1];
   }
}

/******************************************************************************
 Fog

 These cover the picture before any polygon is drawn.
******************************************************************************/

static void draw_fog(new3d_t *r, const new3d_viewport_t *vp, const float *rgba, float attenuation, float ambient,
      const float *spot_colour, const float *spot_ellipse)
{
   /* The alpha of what is behind the polygons: scene_light.inc */
   const float alpha = (128.0f + (r->edges ? 63.0f : 127.0f) * (rgba[3] < 0.0f ? 0.0f : rgba[3] > 1.0f ? 1.0f : rgba[3])) / 255.0f;
   rhi_post_t post;
   int i;

   if (!r->rhi)
   {
      new3d_gl_fog(&r->gl, &vp->rect, rgba, alpha, attenuation, ambient, spot_colour, spot_ellipse);
      return;
   }

   post.rect[0] = post.rect[1] = -1.0f;
   post.rect[2] = post.rect[3] = 1.0f;
   for (i = 0; i < 3; i++)
   {
      post.uv[i] = rgba[i];
      post.a[i]  = rgba[i] * ambient;
      post.c[i]  = spot_colour[i];
   }
   post.uv[3]    = 0.0f;
   post.a[3]     = alpha;
   post.c[3]     = attenuation;
   memcpy(post.b, spot_ellipse, sizeof(post.b));
   r->rhi->scene_fog(&post, &vp->rect);
}

/*
 * This is a best guess at the logic, based upon what games are doing:
 *
 * Ocean Hunter: every viewport has scroll fog values set. It must start with
 * the lowest priority layers, as the higher ones sometimes are garbage.
 * Scud Race: the first viewports in a priority layer are missing scroll
 * values, the later ones all contain valid ones.
 * Daytona 2: does not seem to use scroll fog at all. It sets scroll values for
 * the first viewports, the end ones contain none. The end credits have scroll
 * fog, but constrained to the viewport.
 * VF3: the first viewport only has it set, but with the highest select value?
 * The rest of the viewports in the priority layer contain a lower one.
 * Sega Bass Fishing: the first viewport in priority 1 sets the scroll value.
 * The rest all contain the wrong value and a higher select value.
 * Spikeout Final Edition: the 2nd viewport in the priority layer has scroll
 * values set, none of the others do. It also uses the highest select value.
 *
 * The basic logic seems to be that the Real3D picks the highest scroll fog
 * value of the lowest priority layer that has any. Fogging is constrained to
 * the viewport that sets it. It needs a density or start value to work, but
 * these can come from another viewport if the fog colour is the same.
 *
 * For fullscreen viewports the fogging is probably done at the mixer level,
 * not directly to the frame buffer, otherwise alpha could not work correctly.
 * The spotlight on fog must be drawn with the 3D hardware. Only ECA uses this,
 * maybe Ocean Hunter.
 */
static void draw_scroll_fog(new3d_t *r)
{
   const new3d_viewport_t *vp = NULL;
   float rgba[4];
   unsigned i;
   int priority;

   for (priority = 0; priority < 4 && !vp; priority++)
   {
      for (i = 0; i < r->num_nodes; i++)
      {
         const new3d_viewport_t *other = &r->nodes[i].viewport;

         if (other->priority == priority && other->scroll_fog > (vp ? vp->scroll_fog : 0.0f))
            vp = other;
      }
   }
   if (!vp)
      return;

   memcpy(rgba, vp->fog_colour, sizeof(vp->fog_colour));
   rgba[3] = vp->scroll_fog;

   /* Is there a viewport of that fog colour with a fog density, start or
    * spotlight on fog? If not then fogging is effectively disabled. */
   for (i = 0; i < r->num_nodes; i++)
   {
      const new3d_viewport_t *other = &r->nodes[i].viewport;
      const bool fog      = other->fog_density > 0.0f || other->fog_start > 0.0f || other->scroll_attenuation > 0.0f;
      const bool spot_fog = other->fog_attenuation > 0.0f     /* and its colour is not black */
         && (other->spot_fog_colour[0] > 0.0f || other->spot_fog_colour[1] > 0.0f || other->spot_fog_colour[2] > 0.0f);

      if (other->fog_colour[0] != vp->fog_colour[0] || other->fog_colour[1] != vp->fog_colour[1]
            || other->fog_colour[2] != vp->fog_colour[2] || !(fog || spot_fog))
         continue;
      /* With regular fog the hardware seems to apply only that, and skips the
       * spotlight on fog (ECA) */
      draw_fog(r, vp, rgba, fog && spot_fog ? 0.0f : other->fog_attenuation, other->fog_ambient,
            other->spot_fog_colour, other->spot_ellipse);
      return;
   }
}

/*
 * The logic here is still not totally understood. Some games set a fog ambient
 * which seems to darken the 2D background layer too, when scroll fogging is
 * not set: something like the tile generator's colour times that. At 1.0 it
 * does nothing, lower values darken the image. Scroll fog already takes it
 * into account, as it darkens the fog colour. Like scroll fog this must work
 * at the mixer level, rather than drawing into the frame buffer.
 *
 * Lemans 24: every viewport sets ambient fog. Scroll attenuation is sometimes
 * set (for every viewport) for explosion effects from the exhaust. That has no
 * effect on ambient fog, which would flash otherwise.
 * Sega Rally 2: ambient fog is zero for every viewport in priority layers 1-3
 * with a fog density set. Disabled viewports with priority zero have ambient
 * fog disabled (1.0). It probably does not use ambient fog.
 * VF3: almost all viewports in all priority layers have ambient fog set (< 1.0).
 * The Lost World: an ambient fog value in every viewport, but no density or
 * fog start. It probably does not use ambient fog.
 *
 * So this takes the lowest value of only the first priority layer, of
 * viewports with a fog density or start.
 */
static void draw_ambient_fog(new3d_t *r)
{
   const new3d_viewport_t *vp = NULL;
   float rgba[4];
   int priority = 4;
   unsigned i;

   for (i = 0; i < r->num_nodes; i++)
   {
      if (r->nodes[i].viewport.priority < priority)
         priority = r->nodes[i].viewport.priority;
   }
   for (i = 0; i < r->num_nodes; i++)
   {
      const new3d_viewport_t *other = &r->nodes[i].viewport;

      if (other->priority != priority || other->scroll_fog > 0.0f
            || (other->fog_density <= 0.0f && other->fog_start <= 0.0f))
         continue;
      if (other->fog_ambient < (vp ? vp->fog_ambient : 1.0f))
         vp = other;
   }
   if (!vp)
      return;

   rgba[0] = rgba[1] = rgba[2] = 0.0f;
   rgba[3] = 1.0f - vp->fog_ambient;
   /* The spotlight is assumed not to be used */
   draw_fog(r, vp, rgba, 0.0f, 1.0f, vp->spot_fog_colour, vp->spot_ellipse);
}

/******************************************************************************
 Drawing
******************************************************************************/

static void rhi_viewport(new3d_t *r, const new3d_viewport_t *vp)
{
   rhi_view_t view;

   mat4_copy(view.projection, vp->projection);
   memcpy(view.fog_colour, vp->fog_colour, sizeof(vp->fog_colour));
   view.fog_colour[3]      = vp->fog_start;
   view.fog_params[0]      = vp->fog_density;
   view.fog_params[1]      = vp->fog_attenuation;
   view.fog_params[2]      = vp->fog_ambient;
   view.fog_params[3]      = vp->cota;
   memcpy(view.spot_ellipse, vp->spot_ellipse, sizeof(view.spot_ellipse));
   view.spot_range[0]      = vp->spot_range[0];
   view.spot_range[1]      = vp->spot_range[1];
   view.spot_range[2]      = vp->step == 0x15 ? 1.0f : 0.0f;
   view.spot_range[3]      = vp->intensity_clamp ? 1.0f : 0.0f;
   memcpy(view.spot_colour, vp->spot_colour, sizeof(vp->spot_colour));
   view.spot_colour[3]     = vp->sun_clamp ? 1.0f : 0.0f;
   memcpy(view.spot_fog_colour, vp->spot_fog_colour, sizeof(vp->spot_fog_colour));
   view.spot_fog_colour[3] = 0.0f;
   memcpy(view.sun_vector, vp->sun_vector, sizeof(vp->sun_vector));
   view.sun_vector[3]      = vp->sun_intensity;
   view.misc[0]            = vp->ambient_intensity;
   view.misc[1] = view.misc[2] = 0.0f;
   view.misc[3] = r->edges ? 1.0f : 0.0f;
   r->rhi->scene_view(&view, &vp->rect);
}

static void rhi_model(new3d_t *r, const new3d_model_t *model)
{
   int row, column;

   for (row = 0; row < 3; row++)
   {
      for (column = 0; column < 4; column++)
         r->draw.model[row * 4 + column] = model->matrix[CM(row, column)];
   }
   r->draw.params[0] = model->scale;
   r->draw.params[1] = model->alpha;
   r->draw_x         = model->texture_x;
   r->draw_y         = model->texture_y;
   r->draw_page      = model->page;
}

static void rhi_draw(new3d_t *r, const new3d_mesh_t *mesh)
{
   r->draw.params[2] = mesh->fog_intensity;
   r->draw.params[3] = mesh->specular_value;
   r->draw.bits[0]   = mesh->rhi_bits | (((mesh->page ^ r->draw_page) & 1) ? RHI_BIT_PAGE : 0);
   r->draw.bits[1]   = RHI_PACK(mesh->x + r->draw_x, mesh->y + r->draw_y);
   r->draw.bits[2]   = RHI_PACK(mesh->width, mesh->height);
   r->rhi->scene_draw(&r->draw, (unsigned)mesh->first_vertex, (unsigned)mesh->num_vertices);
}

/* Whether a priority layer has polygons, of a high priority or not */
static bool has_polygons(const new3d_t *r, int priority, bool overlay)
{
   unsigned i, j, k;

   for (i = 0; i < r->num_nodes; i++)
   {
      const node_t *node = &r->nodes[i];

      if (node->viewport.priority != priority)
         continue;
      for (j = 0; j < node->num_models; j++)
      {
         const new3d_model_t *model = &r->models[node->first_model + j];

         if (!overlay)
            return true;
         for (k = 0; k < model->num_meshes; k++)
            if (model->meshes[k].high_priority)
               return true;
      }
   }
   return false;
}

/* The viewport with the line of sight of a priority layer, or NULL */
static const new3d_viewport_t *los_viewport(const new3d_t *r, int priority)
{
   unsigned i;

   for (i = 0; i < r->num_nodes; i++)
   {
      const new3d_viewport_t *vp = &r->nodes[i].viewport;

      if (vp->priority == priority && (vp->los_x || vp->los_y))
         return vp;
   }
   return NULL;
}

/* All polygons in the game's order, the translucent ones too: see scene_light.inc */
static void draw_pass(new3d_t *r, int priority, bool overlay)
{
   unsigned i, j, k;
   int layered;

   if (r->rhi)
      r->rhi->scene_pass();
   else
      new3d_gl_pass(&r->gl, !overlay && los_viewport(r, priority));

   for (i = 0; i < r->num_nodes; i++)
   {
      const node_t *node = &r->nodes[i];

      if (node->viewport.priority != priority || !node->num_models)
         continue;
      if (r->rhi)
         rhi_viewport(r, &node->viewport);
      else
         new3d_gl_viewport(&r->gl, &node->viewport);

      /* PRO-1000: layered polygons (decals) go after all other geometry in the
       * viewport, so they are tested against the surface they sit on */
      for (layered = 0; layered < 2; layered++)
      {
         for (j = 0; j < node->num_models; j++)
         {
            const new3d_model_t *model = &r->models[node->first_model + j];
            bool loaded                = false;

            for (k = 0; k < model->num_meshes; k++)
            {
               const new3d_mesh_t *mesh = &model->meshes[k];

               if (mesh->layered != (layered == 1) || mesh->high_priority != overlay)
                  continue;
               if (r->rhi)
               {
                  if (!loaded)
                     rhi_model(r, model);
                  rhi_draw(r, mesh);
               }
               else
               {
                  if (!loaded)
                     new3d_gl_model(&r->gl, model);
                  new3d_gl_draw(&r->gl, mesh);
               }
               loaded = true;
            }
         }
      }
   }
}

/* Asks for the depth at the line of sight position of a priority layer */
static void request_los(new3d_t *r, int priority)
{
   const new3d_viewport_t *vp = los_viewport(r, priority);
   int x, y;

   if (!vp)
      return;
   x = (int)r->x_offset + (int)((float)vp->los_x * r->x_ratio);
   y = (int)r->y_offset + (int)((float)(384 - vp->los_y) * r->y_ratio);
   if (x < 0 || y < 0 || x >= (int)r->total_x_res || y >= (int)r->total_y_res)
      return;
   if (r->rhi)
      r->rhi->los_request((unsigned)priority, RHI_PACK(x, y));
   else
      new3d_gl_los_request(&r->gl, priority, x, y);
}

/* Shows the CPU the lines of sight of the last frame but one, and gets those
 * of the last */
static void collect_los(new3d_t *r)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      float depth      = 0.0f;
      unsigned stencil = 0;
      UINT32 value     = 0;

      if (r->rhi ? r->rhi->los_result((unsigned)i, &depth, &stencil)
            : new3d_gl_los_result(&r->gl, i, &depth, &stencil))
      {
         /* The distance the hardware reports. Its lowest bit says whether
          * something is there. */
         value = bits_of(depth / NEAR_PLANE);
         value = (stencil & 0x80) ? value & ~1u : value | 1;
      }
      retro_atomic_store_release_int(&r->los_visible[i], (int)value);
   }
}

/******************************************************************************
 A frame
******************************************************************************/

/* The scene is built straight into the memory the GPU reads. With OpenGL the
 * mapped range follows the number of vertices of the last frames; whatever
 * exceeds it is staged. */
static void map_ram_vertices(new3d_t *r)
{
   if (r->rhi)
   {
      r->ram_half     = 0;
      r->ram_map_size = RHI_RAM_VERTS;
      r->ram_map      = (rhi_vertex_t *)r->rhi->ram_map();
   }
   else
   {
      const int wanted = r->num_ram_vertices + r->num_ram_vertices / 2;

      if (wanted > r->ram_map_size || wanted < r->ram_map_size / 4)
         r->ram_map_size = wanted;
      if (r->ram_map_size < 4096)
         r->ram_map_size = 4096;
      if (r->ram_map_size > RHI_RAM_VERTS)
         r->ram_map_size = RHI_RAM_VERTS;
      r->ram_half     ^= 1;
      r->ram_map       = new3d_gl_map_vertices(&r->gl, RHI_ROM_VERTS + r->ram_half * RHI_RAM_VERTS, r->ram_map_size);
   }
   r->num_ram_vertices = 0;
   r->num_ram_staged   = 0;
}

static void upload_static(new3d_t *r, const staging_t *staging, int first)
{
   if (!staging->count)
      return;
   if (r->rhi)
      r->rhi->rom_upload((unsigned)first, staging->count, staging->vertices);
   else
      new3d_gl_upload_vertices(&r->gl, first, (int)staging->count, staging->vertices, false);
}

static void flush_vertices(new3d_t *r)
{
   const int mapped = r->num_ram_vertices - (int)r->num_ram_staged;

   if (r->rhi)
   {
      if (r->ram_map)
         r->rhi->ram_unmap((unsigned)r->num_ram_vertices);
   }
   else
   {
      if (r->ram_map)
         new3d_gl_unmap_vertices(&r->gl, mapped);
      if (r->num_ram_staged)
         new3d_gl_upload_vertices(&r->gl, RHI_ROM_VERTS + r->ram_half * RHI_RAM_VERTS + mapped,
               (int)r->num_ram_staged, r->ram_staging, true);
   }
   r->ram_map = NULL;

   upload_static(r, &r->kept_staging, FIRST_KEPT + r->num_kept_vertices);
   r->num_kept_vertices += (int)r->kept_staging.count;
   r->kept_staging.count = 0;

   upload_static(r, &r->rom_staging, r->num_rom_vertices);
   r->num_rom_vertices += (int)r->rom_staging.count;
   r->rom_staging.count = 0;
   /* A game can show nearly all that it has at once when it starts. That much is not needed again. */
   if (r->rom_staging.max > MOST_STAGED)
   {
      rhi_vertex_t *smaller = (rhi_vertex_t *)realloc(r->rom_staging.vertices, MOST_STAGED * sizeof(*smaller));

      if (smaller)
      {
         r->rom_staging.vertices = smaller;
         r->rom_staging.max      = MOST_STAGED;
      }
   }
}

static void new3d_render_frame(void *object)
{
   static const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
   new3d_t *r = (new3d_t *)object;
   int priority;

   collect_los(r);

   /* What the last frame had */
   r->num_nodes    = 0;
   r->num_models   = 0;
   r->num_siblings = 0;
   mesh_pool_rewind(&r->ram_meshes);
   /* Some models had no room. All are dropped if they fit without those that are not seen any more, or if these are many. If
    * the scene is just too large, what there is of it stays. */
   if (     r->num_rom_missing && r->no_keeping
         && (r->num_rom_drawn + r->num_rom_missing < RHI_ROM_VERTS || r->num_rom_drawn < r->num_rom_vertices / 8 * 7))
   {
      mesh_pool_rewind(&r->rom_meshes);
      if (r->rom_models)
         memset(r->rom_models, 0, r->rom_models_size * sizeof(*r->rom_models));
      r->num_rom_models    = 0;
      r->num_rom_vertices  = 0;
      r->num_rom_missing   = 0;
      r->no_keeping        = false;
   }

   /* The room for models that are kept: the ROM needs it, or many in it are not drawn any more */
   if (!r->no_keeping && (r->num_rom_missing || r->num_rom_vertices > FIRST_KEPT - KEPT_MARGIN))
   {
      drop_ram_models(r);
      r->no_keeping = true;
      r->room++;
   }
   r->num_rom_drawn   = 0;
   r->num_rom_missing = 0;
   if (     (r->kept_overflow && r->num_kept_drawn < r->num_kept_vertices / 2)
         || r->num_ram_models >= MAX_RAM_MODELS || r->num_ram_words >= MAX_RAM_WORDS)
      drop_ram_models(r);
   r->num_kept_drawn = 0;
   if (!++r->frame)
   {
      drop_ram_models(r);
      r->frame = 1;
   }

   /* Block culling turns the 3D off */
   if (retro_atomic_load_acquire_int(&r->block_culling) && !r->no_white_flash)
   {
      if (r->rhi)
         r->rhi->main_clear(white);
      else
         new3d_gl_white(r->target);
      return;
   }

   map_ram_vertices(r);
   build_scene(r);
   flush_vertices(r);

   if (r->rhi)
      r->rhi->scene_begin();
   else
      new3d_gl_scene_begin(&r->gl);
   draw_ambient_fog(r);
   draw_scroll_fog(r);

   for (priority = 0; priority < 4; priority++)
   {
      if (!has_polygons(r, priority, false))
         continue;
      draw_pass(r, priority, false);
      request_los(r, priority);
      if (has_polygons(r, priority, true))
         draw_pass(r, priority, true);
   }

   if (r->rhi)
      r->rhi->scene_end();
   else
      new3d_gl_scene_end(&r->gl, r->target);
}

/******************************************************************************
 Textures
******************************************************************************/

/* @y: from the start of the page */
static void upload_level(new3d_t *r, int page, int level, int x, int y, int width, int height)
{
   /* Where each level is in a page */
   static const int x_base[BANK_LEVELS] = { 0, 1024, 1536, 1792, 1920, 1984, 2016, 2032, 2040, 2044, 2046 };
   static const int y_base[BANK_LEVELS] = { 0, 512, 768, 896, 960, 992, 1008, 1016, 1020, 1022, 1023 };
   const UINT16 *texels;
   rhi_rect_t rect;
   int first, last;

   if (level < 0 || level >= BANK_LEVELS)
      return;
   rect.x     = x - x_base[level];
   rect.y     = y - y_base[level];
   rect.width = width;
   first      = rect.y < 0 ? -rect.y : 0;
   last       = (RHI_BANK_HEIGHT >> level) - rect.y;
   if (last > height)
      last    = height;

   /* Games upload textures that stick out of the sheet. Only the rows inside
    * of it exist. */
   if (rect.x < 0 || rect.x + width > (RHI_BANK_WIDTH >> level) || first >= last)
      return;
   rect.y     += first;
   rect.height = last - first;

   texels = r->texture_ram + (size_t)(page * RHI_BANK_HEIGHT + y + first) * RHI_BANK_WIDTH + x;
   if (r->rhi)
      r->rhi->bank_upload((unsigned)page, (unsigned)level, (unsigned)rect.x, (unsigned)rect.y,
            (unsigned)rect.width, (unsigned)rect.height, texels);
   else
      new3d_gl_bank_upload(&r->gl, page, level, &rect, texels);
}

static void new3d_upload_textures(void *object, unsigned level, unsigned x, unsigned y, unsigned width,
      unsigned height)
{
   new3d_t *r = (new3d_t *)object;

   if (width == 2048 && height == 2048)      /* the whole sheet, with all of its levels */
   {
      int i, base_x = 0, base_y = 0;

      for (i = 0; i < BANK_LEVELS; i++)
      {
         const int level_width  = RHI_BANK_WIDTH >> i;
         const int level_height = RHI_BANK_HEIGHT >> i;

         upload_level(r, 0, i, base_x, base_y, level_width, level_height);
         upload_level(r, 1, i, base_x, base_y, level_width, level_height);
         base_x += level_width / 2;
         base_y += level_height / 2;
      }
      return;
   }
   upload_level(r, (int)((y / RHI_BANK_HEIGHT) & 1), (int)level, (int)x, (int)(y % RHI_BANK_HEIGHT), (int)width,
         (int)height);
}

/******************************************************************************
 Interface
******************************************************************************/

static void new3d_attach_memory(void *object, const UINT32 *culling_ram_lo, const UINT32 *culling_ram_hi,
      const UINT32 *poly_ram, const UINT32 *vrom, const UINT16 *texture_ram)
{
   new3d_t *r = (new3d_t *)object;

   r->culling_ram_lo = culling_ram_lo;
   r->culling_ram_hi = culling_ram_hi;
   r->poly_ram       = poly_ram;
   r->vrom           = vrom;
   r->texture_ram    = texture_ram;
}

static void new3d_set_stepping(void *object, int stepping)
{
   new3d_t *r = (new3d_t *)object;

   r->step = stepping;
   if (stepping == 0x15 || stepping == 0x20 || stepping == 0x21)
   {
      r->node_offset       = 0;                    /* culling nodes are 10 words */
      r->vertex_factor     = 1.0f / 2048.0f;       /* vertices are in 13.11 format */
      r->texture_np_factor = 1.0f / 16384.0f;      /* texture NP values are in 10.14 */
   }
   else
   {
      r->step              = 0x10;
      r->node_offset       = 2;                    /* 8 words */
      r->vertex_factor     = 1.0f / 128.0f;        /* 17.7 */
      r->texture_np_factor = 1.0f / 4096.0f;       /* 12.12 */
   }
}

static void new3d_set_sun_clamp(void *object, bool enable)
{
   retro_atomic_store_release_int(&((new3d_t *)object)->sun_clamp, enable);
}

static void new3d_set_block_culling(void *object, bool enable)
{
   retro_atomic_store_release_int(&((new3d_t *)object)->block_culling, enable);
}

static float new3d_los_value(void *object, int layer)
{
   return float_of((UINT32)retro_atomic_load_acquire_int(&((new3d_t *)object)->los_visible[layer]));
}

static bool new3d_configure(void *object, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned target)
{
   new3d_t *r = (new3d_t *)object;

   r->x_ratio     = (float)x_res * (float)(1.0 / 496.0);
   r->y_ratio     = (float)y_res * (float)(1.0 / 384.0);
   r->x_offset    = x_offset;
   r->y_offset    = y_offset;
   r->total_x_res = total_x_res;
   r->total_y_res = total_y_res;
   r->target      = target;
   if (r->rhi)
      return true;                    /* rhi_backend_t.configure has the size */
   if (!new3d_gl_resize(&r->gl, (int)total_x_res, (int)total_y_res))
      return false;
   new3d_gl_warm_up(&r->gl);
   return true;
}

static void new3d_set_render_target(void *object, unsigned target)
{
   ((new3d_t *)object)->target = target;
}

static void new3d_free(void *object)
{
   new3d_t *r = (new3d_t *)object;

   if (!r->rhi)
      new3d_gl_free(&r->gl);
   mesh_pool_free(&r->rom_meshes);
   mesh_pool_free(&r->ram_meshes);
   mesh_pool_free(&r->kept_meshes);
   free(r->ram_models);
   free(r->ram_words);
   free(r->siblings);
   free(r->nodes);
   free(r->models);
   free(r->poly_materials);
   free(r->materials);
   free(r->buckets);
   free(r->rom_models);
   free(r->rom_staging.vertices);
   free(r->kept_staging.vertices);
   free(r->ram_staging);
   free(r);
}

bool new3d_create(render3d_t *render, const new3d_config_t *config)
{
   new3d_t *r = (new3d_t *)calloc(1, sizeof(*r));
   int i;

   if (!r)
      return false;
   r->rhi            = config->rhi;
   r->wide_screen    = config->wide_screen;
   r->no_white_flash = config->no_white_flash;
   r->colour_table   = 0x400;
   retro_atomic_int_init(&r->sun_clamp, 1);
   retro_atomic_int_init(&r->block_culling, 0);
   for (i = 0; i < 4; i++)
      retro_atomic_int_init(&r->los_visible[i], 0);
   new3d_set_stepping(r, 0x10);
   r->room           = 1;

   /* As much as games mostly need, so that it is not looked for while they run. It works without, too. */
   r->ram_models     = (ram_model_t *)calloc(RAM_MODELS, sizeof(*r->ram_models));
   r->ram_words      = (UINT32 *)malloc(MAX_RAM_WORDS * sizeof(*r->ram_words));
   r->rom_models     = (rom_model_t *)calloc(ROM_MODELS, sizeof(*r->rom_models));
   if (r->rom_models)
      r->rom_models_size = ROM_MODELS;
   reserve((void **)&r->rom_staging.vertices, &r->rom_staging.max, MOST_STAGED, sizeof(*r->rom_staging.vertices));
   reserve((void **)&r->kept_staging.vertices, &r->kept_staging.max, 0x4000, sizeof(*r->kept_staging.vertices));
   reserve((void **)&r->ram_staging, &r->max_ram_staged, 0x4000, sizeof(*r->ram_staging));
   reserve((void **)&r->models, &r->max_models, 0x2000, sizeof(*r->models));
   reserve((void **)&r->nodes, &r->max_nodes, 128, sizeof(*r->nodes));
   reserve((void **)&r->siblings, &r->max_siblings, 1024, sizeof(*r->siblings));
   reserve((void **)&r->materials, &r->max_materials, 512, sizeof(*r->materials));
   reserve((void **)&r->buckets, &r->max_buckets, 1109, sizeof(*r->buckets));
   reserve((void **)&r->poly_materials, &r->max_poly_materials, 0x1000, sizeof(*r->poly_materials));

   if (r->rhi)
   {
      r->quads = config->quads && (r->rhi->caps() & RHI_CAP_QUADS);
      r->edges = config->edges && (r->rhi->caps() & RHI_CAP_EDGES);
   }
   else
   {
      r->edges = config->edges;
#if !defined(ANDROID) && !defined(CORE_GLES)
      r->quads = config->quads;
#endif
      /* What is wrong with a shader has been logged */
      new3d_gl_init(&r->gl, &r->quads, r->edges);
   }

   render->real3d.object            = r;
   render->real3d.attach_memory     = new3d_attach_memory;
   render->real3d.set_stepping      = new3d_set_stepping;
   render->real3d.upload_textures   = new3d_upload_textures;
   render->real3d.set_sun_clamp     = new3d_set_sun_clamp;
   render->real3d.set_block_culling = new3d_set_block_culling;
   render->real3d.los_value         = new3d_los_value;
   render->real3d.render_frame      = new3d_render_frame;
   render->configure                = new3d_configure;
   render->set_render_target        = new3d_set_render_target;
   render->free                     = new3d_free;
   return true;
}
