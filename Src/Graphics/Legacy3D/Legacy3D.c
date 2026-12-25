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
 * Legacy3D.c
 *
 * The older renderer of the Real3D's scenes. It is less accurate than New3D,
 * and draws with a single pass of OpenGL 2 class shaders.
 *
 * Models are decoded once for each texture offset they are seen with. Those
 * in ROM stay in the static cache; those in polygon RAM, and those that take
 * colours from there, are in the dynamic one, which starts empty every frame.
 *
 * Viewports
 * ---------
 *
 * Ville Linde passed along the following information:
 *
 *    - Bit 0x20 of viewport word 0 disables the viewport when set, according
 *      to Scud Race's secret menu. Not yet known whether any game uses this.
 *    - Bits 0x300 of word 0 constitute the viewport number (0-3). Not sure how
 *      this relates to the priority bits (0x18).
 *
 * Spotlight
 * ---------
 *
 * Spotlight illumination occurs between two Z ranges within an ellipse
 * specified in coordinates that ought to be relative to the viewport. They
 * actually appear to be defined in terms of physical display coordinates
 * regardless of the size of the viewport, although this has not been 100%
 * confirmed.
 *
 * The parameters that describe the ellipse in display coordinates are:
 *
 *    cx,cy Center point.
 *    a,b   Width (or rather, half-width) and height of spotlight.
 *
 * These correspond to the standard form of the ellipse equation:
 *
 *    ((x-cx)/a)^2 + ((y-cy)/b)^2 = 1
 *
 * It is trivial to test whether a point lies inside an ellipse by plugging
 * it into the equation and checking to see if it is less than or equal to
 * 1. The a and b parameters appear to be stored as values w and h, which
 * range from 0 to 255 (according to the Scud Race debug menu) but which
 * may be up to 16 bits (this has not been observed). They are already
 * inverted, scaled by the screen size, and squared.
 *
 *    w = (496/a)^2 ->  a = 496/sqrt(w)
 *    h = (384/b)^2 ->  b = 384/sqrt(h)
 *
 * This is mostly a guess. It is almost certain, however, based on
 * observations of the Scud Race backfire effect that w and h are related
 * to spotlight size in an inverse-square-root fashion. The spotlight in
 * view 3 should be smaller than in view 4, but the values are actually
 * larger. Here is some data:
 *
 *    View 3:
 *      X,Y=247,342
 *      W,H=24,16
 *      N,F=1e-9,200
 *      Car translation length: 4.93
 *    View 4:
 *      X,Y=247,317
 *      W,H=48,32
 *      N,F=1e-9,200
 *      Car translation length: 7.5
 *
 * The translation length is the total translation vector for the car model
 * extracted by applying the scene matrices. Note that sqrt(48/24) = 1.4
 * and 7.5/4.93 = 1.52, a fairly close match.
 *
 * It remains unknown whether the spotlight parameters are relative to the
 * physical display resolution (496x384), as computed here, or the viewport
 * size. What is needed is an example of a spotlight in a viewport whose
 * dimensions are not 496x384.
 *
 * The spotlight near and far ranges are in viewspace (eye) coordinates.
 * The inverse of the near range is specified and the far range is stored
 * as a displacement (I think) from the near range. Color is RGB111.
 *
 * The spotlight should be smooth at the edges. Using the magnitude of the
 * ellipse test works well -- when it is 1.0, the spotlight should be fully
 * attenuated (0 intensity) and when it is 0.0, render at full intensity.
 *
 * Alpha Processing
 * ----------------
 * When processing "alpha" (translucent) polygons, alpha values range from 0.0,
 * completely transparent, to 1.0, completely opaque. This appears to be the
 * same convention as for Model 3 and corresponds to a blend mode setting of:
 * glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA).
 *
 * For all texels and colors which do not include an alpha channel, for
 * translucency to work properly, the alpha channel must be set to opaque.
 * Contour textures use T=1 to indicate transparency, therefore their alpha
 * value must be inverted.
 *
 * Translucent Polygons
 * --------------------
 * The 32-level polygon translucency appears to be applied as follows
 *
 *    1. If polygon is untextured, fragment color is the polygon color and
 *       the translucency level becomes the alpha channel.
 *    2. If contour textures are used, the translucency level becomes the
 *       alpha channel regardless of the contour bit. I assume that contour
 *       bit processing is still carried out, if enabled, however.
 *    3. If the texture format is RGBA4, translucency is multiplied by texel
 *       alpha.
 *    4. Other texture formats: ???
 *
 * A simple way to handle this is to force alpha to 1.0 for polygon colors,
 * discard fragments if required by the contour setting (forcing alpha to 1.0
 * otherwise), and then in the end, multiplying whatever alpha value remains by
 * the translucency level.
 *
 * List of Safeguards
 * ------------------
 * During boot-up, many games load up scene data that cannot feasibly be
 * processed (way too many models). This occurs in Scud Race and Virtual On 2,
 * for example. This is currently being handled by attempting to detect the
 * defective scenes.
 *
 *    1. Scud Race: the coordinate system matrix is checked for vectors whose
 *       magnitudes are not 1.0.
 *    2. Virtual On 2: model 0x200000 is not rendered.
 *
 * There are probably better ways of doing it.
 */

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <streams/file_stream.h>

#include "Legacy3D.h"
#include "Graphics/Mat4.h"
#include "Graphics/Render2D.h"
#include "OSD/Logger.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

#define NUM_STATIC_VERTICES   700000   /* as many of these as there is room for */
#define NUM_DYNAMIC_VERTICES  64000
#define NUM_LOCAL_VERTICES    32768    /* the most a model has of either state */
#define NUM_STATIC_MODELS     10000
#define NUM_DYNAMIC_MODELS    1024

/* A double sided quad */
#define MAX_POLY_VERTICES     12

/* Culling nodes and their siblings. 64 are too few for Star Wars Trilogy
 * (Hoth). */
#define MAX_NODE_DEPTH        576
#define MAX_LIST_DEPTH        3        /* several Step 2.1 games require this safeguard */
/* Viewports in a scene. More than any game has: loops end here. */
#define MAX_VIEWPORTS         1024

#define CULLING_RAM_LO_WORDS  0x100000
#define CULLING_RAM_HI_WORDS  0x40000
#define POLY_RAM_WORDS        0x100000
#define VROM_WORDS            0x1000000

#define SHEET_SIZE            2048     /* the Real3D's texture memory, in texels */
#define TILE_SIZE             32       /* textures are multiples of this */
#define SHEET_TILES           (SHEET_SIZE / TILE_SIZE)
#define MAX_TEXTURE_SIZE      1024
#define NUM_FORMATS           8

#define POLY_HEADER_WORDS     7
#define POLY_VERTEX_WORDS     4

/*
 * Polygon header bits:
 *
 *    31  30  29  28  27  26  25  24  23  22  21  20  19  18  17  16  15  14  13  12  11  10   9   8   7   6   5   4   3   2   1   0
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 0 | S | S | S | S | S | S | CW| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID| ID|DS1|DS2| SE|TYP|PNT|SMO|LNK|LNK|LNK|LNK|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 1 | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X | X |EDG|TAS|FIX|DBL|SMT|END|COL|LOS|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 2 | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y | Y |MTX|MTX|MTX|MTE|MLD|MLD|TXM|TYM|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 3 | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z | Z |TXS|TYS|TXW|TXW|TXW|TXH|TXH|TXH|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 4 |S/R|S/R|S/R|S/R|S/R|S/R|S/R|S/R|S/G|S/G|S/G|S/G|I/G|I/G|I/G|I/G|I/B|I/B|I/B|I/B|I/B|I/B|I/B|I/B|MAP| TP|TX?| TX| TX| TX| TX| TX|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 5 |TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP|TNP| TX|TY?|TY?| TY| TY| TY| TY| TY|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 * 6 |TRN|MOF|MOF|MOF|MOF|MOF|MOF|MOF|OPQ| TL| TL| TL| TL| TL|PAT|LUM|FOG|FOG|FOG|FOG|FOG|TEN|TFM|TFM|TFM|SHI|SHI|HIP|LAY|TLM|TLM|TLM|
 *   +---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+---+
 *
 *  S   Specular                  Specular coefficient
 *  CW  Clockwise                 Clockwise data
 *  ID  Node Identifier           A numerical identifier that increments for each polygon in the model
 *  DS1 Discard 1                 Indicates polygon is invalid and must be discarded
 *  DS2 Discard 2                 Indicates polygon is invalid and must be discarded
 *  SE  Enable specular           Enable specular lighting
 *  TYP Vertex Count (Type)       0 = Triangle, 1 = Quad
 *  PNT Polygon is Points         ?
 *  SMO Smoothing                 ?
 *  LNK Link                      Strip link information
 *  X   Normal X                  Lighting normal X component (2.22 fixed-point)
 *  Y   Normal Y
 *  Z   Normal Z
 *  EDG Edge On Translucency      ?
 *  TAS Texture Address Scale     Texture coordinate format: 0 = 13.3 unsigned fixed-point, 1 = unsigned 16 bits
 *  FIX Fixed Shading             0 = Vertex normals are present, 1 = Vertex normal X contains fixed shading intensity
 *  DBL Double-sided              0 = Single-sided polygon, 1 = Double-sided
 *  SMT Smooth Shading            0 = Flat shading (use polygon normal), 1 = Smooth shading (use vertex normals)
 *  END Last polygon              1 = Last polygon in model
 *  COL Actual Color              Polygon color format: 0 = Color table index (S, I), 1 = RGB
 *  LOS No LOS Return             ?
 *  MTX Microtexture Map Select
 *  MTE Microtexture Enable       0 = No microtexture, 1 = Microtexture enabled
 *  MLD Microtexture Min LOD      ?
 *  TXM X Mirror                  Texture repeat mode: 0 = Wrap, 1 = Mirror
 *  TYM Y Mirror
 *  TXS X Wrap Smoothing          0 = No wrap smoothing, 1 = Affects texture sampling across wrapped boundary
 *  TYS Y Wrap Smoothing
 *  TXW Map Size X                Texture map size: 000 = 32, 001 = 64, 010 = 128, 011 = 256, 100 = 512
 *  TXH Map Size Y
 *  S   Sensor color index        Color table index when using sensor colors (unknown how to enable)
 *  I   Color index               Color table index for non-sensor color mode
 *  R   Red
 *  G   Green
 *  B   Blue
 *  MAP Translator Map Select     ?
 *  TP  Even Bank Select          Texture page: 0 = First 2048x1024 page, 1 = Second page
 *  TX  Texture X                 Texture X position within page in units of 32 pixels
 *  TY  Texture Y                 Texture Y position within page in units of 32 pixels
 *  TNP Texture NP                ?
 *  TRN Contour Texture Enable    0 = No transparency, 1 = Process A1RGB5 pixels with A set as transparent (note: affects other alpha formats, too)
 *  MOF Translator Map Offset     ?
 *  OPQ Opaque                    0 = Polygon is translucent (32 levels of transparency), 1 = Polygon is opaque
 *  TL  Transparency Level        32 levels of transparency
 *  PAT Tanslucency Pattern Select
 *  LUM Luminous Feature          0 = Lighting enabled, 1 = Lighting disabled (luminous)
 *  FOG Light Modifier            Effect of fog on luminous polygons (0 = full fog effect, 31 = no fog)
 *  TEN Enable Texture Modulation 0 = Do not texture, 1 = Texture
 *  TFM Texture Mode              Texture format
 *  SHI Shininess
 *  HIP High Priority             1 = High priority polygon (drawn on top of all polygons in viewport w/out Z testing?)
 *  LAY Layered Polygon           1 = Layered polygon (some sort of stencil processing)
 *  TLM Translucency Mode         ?
 */

/******************************************************************************
 Types
******************************************************************************/

/* Polygons are drawn in two rounds */
enum poly_state
{
   STATE_NORMAL = 0,
   STATE_ALPHA,
   NUM_STATES
};

/* A vertex as polygons share it */
typedef struct vertex
{
   float position[3];
   float normal[3];
   float tex_coord[2];           /* in texels, relative to the texture */
   float intensity;              /* fixed shading */
} vertex_t;

/* ...and as the shaders have it. All but position, normal, texture
 * coordinates and, with fixed shading, colour are those of the polygon. */
typedef struct gl_vertex
{
   float position[3];
   float normal[3];
   float colour[3];              /* material colour, if textured */
   float translucence;           /* 0 fully transparent, 1 opaque */
   float light_enable;           /* 0 luminous, 1 lighting enabled */
   float specular;               /* coefficient, 0 if disabled */
   float shininess;              /* specular power */
   float fog_intensity;          /* 0 no fog applied, 1 all of it */
   float tex_coord[2];
   float texture[4];             /* position in the texture map and size, in texels */
   float tex_params[4];          /* 1 textured, 0 not; 1 discard transparent texels, -1 do not;
                                    1 mirrored, 0 plain repeat for U and for V */
   float tex_format;             /* 0 is a contour texture */
   float tex_map;
} gl_vertex_t;

/* The inputs of the vertex shader. A shader of the user's may lack some. */
static const struct
{
   const char *name;
   GLint size;
   size_t offset;
} attributes[] = {
   { "inVertex",     3, offsetof(gl_vertex_t, position)      },
   { "inNormal",     3, offsetof(gl_vertex_t, normal)        },
   { "inColor",      3, offsetof(gl_vertex_t, colour)        },
   { "inTexCoord",   2, offsetof(gl_vertex_t, tex_coord)     },
   { "subTexture",   4, offsetof(gl_vertex_t, texture)       },
   { "texParams",    4, offsetof(gl_vertex_t, tex_params)    },
   { "texFormat",    1, offsetof(gl_vertex_t, tex_format)    },
   { "texMap",       1, offsetof(gl_vertex_t, tex_map)       },
   { "transLevel",   1, offsetof(gl_vertex_t, translucence)  },
   { "lightEnable",  1, offsetof(gl_vertex_t, light_enable)  },
   { "specular",     1, offsetof(gl_vertex_t, specular)      },
   { "shininess",    1, offsetof(gl_vertex_t, shininess)     },
   { "fogIntensity", 1, offsetof(gl_vertex_t, fog_intensity) }
};

#define NUM_ATTRIBUTES COUNT(attributes)

enum uniform
{
   U_MODEL_VIEW = 0,
   U_PROJECTION,
   U_LIGHTING,
   U_MAP_SIZE,
   U_SPOT_ELLIPSE,
   U_SPOT_RANGE,
   U_SPOT_COLOUR,
   U_FOG_DENSITY,
   U_FOG_START,
   U_FOG_COLOUR,
   NUM_UNIFORMS
};

static const char *const uniform_names[] = {
   "modelViewMatrix",
   "projectionMatrix",
   "lighting",
   "mapSize",
   "spotEllipse",
   "spotRange",
   "spotColor",
   "fogDensity",
   "fogStart",
   "fogColor"
};

typedef char uniforms_have_names[COUNT(uniform_names) == NUM_UNIFORMS ? 1 : -1];

/*
 * A model with a texture offset, as the vertex buffer of its cache has it. A
 * model may have both layered and other polygons, but that is not supported
 * here: it is drawn with the stencil test only if all of its polygons are
 * layered, or likely to be a shadow. On the hardware shadows are most likely
 * done with stipple masks. This makes them look nicer.
 */
typedef struct model
{
   UINT32 address;
   unsigned texture_state;       /* the texture offset, as in the culling node */
   unsigned first[NUM_STATES];   /* vertices */
   unsigned count[NUM_STATES];
   unsigned first_texture;       /* those it has, in model_cache_t.textures */
   unsigned num_textures;
   unsigned uploads;             /* legacy3d_t.num_uploads when they were last decoded */
   bool stencil;
} model_t;

/* An instance of a model, to be drawn */
typedef struct instance
{
   float matrix[16];             /* modelview */
   unsigned first, count;        /* vertices */
   unsigned viewport;
   GLenum front_face;            /* 0 if both are drawn */
   bool stencil;
} instance_t;

typedef struct draw_list
{
   instance_t *instances;
   unsigned count, capacity;
} draw_list_t;

typedef struct model_cache
{
   GLuint vertices;              /* vertex buffer */
   unsigned num_vertices, max_vertices;
   model_t *models;
   unsigned num_models, max_models;
   INT16 *table;                 /* by address and texture offset: one more than
                                    the index of a model, 0 for none */
   unsigned table_size;          /* a power of two */
   UINT32 *textures;             /* of the static models, see texture_ref() */
   unsigned num_textures, max_textures;
   draw_list_t lists[NUM_STATES];
   bool dynamic;
} model_cache_t;

typedef struct viewport
{
   float projection[16];
   float lighting[6];            /* sun direction and intensity, ambient intensity */
   float spot_ellipse[4];
   float spot_range[2];
   float spot_colour[3];
   float fog_colour[3];
   float fog_density;
   float fog_start;
   rhi_rect_t rect;              /* in pixels of the display, y up */
} viewport_t;

/* What textures are added to by culling nodes */
typedef struct texture_offset
{
   int x, y;
   int bank;                     /* 1024 to swap banks */
   unsigned state;               /* the bits all of this comes from */
} texture_offset_t;

/* Where a texture format is stored */
typedef struct sheet
{
   unsigned map;                 /* texture map, which may have several sheets */
   int x, y;                     /* position in it */
   UINT8 formats[SHEET_TILES][SHEET_TILES];  /* one more than the format that a tile
                                                is decoded from, 0 if it is not */
} sheet_t;

typedef struct legacy3d
{
   legacy3d_config_t config;

   const UINT32 *culling_ram_lo; /* 4 MB */
   const UINT32 *culling_ram_hi; /* 1 MB */
   const UINT32 *poly_ram;       /* 4 MB */
   const UINT32 *vrom;           /* 64 MB */
   const UINT16 *texture_ram;    /* 8 MB */

   /* Display */
   float x_ratio, y_ratio;
   unsigned x_offset, y_offset;
   unsigned total_x_res;
   GLuint target;                /* framebuffer to draw to */

   /* Stepping */
   int step;
   int node_offset;              /* to subtract for words 3 and higher of culling nodes */
   float vertex_factor;          /* fixed point conversion for vertices */

   /* While walking the scene */
   const float *matrix_base;
   float matrix[16];             /* modelview */
   float z_sign;                 /* which way the Z axis of its base goes */
   texture_offset_t texture_offset;
   UINT32 colour_table;          /* in polygon RAM */
   int node_depth, list_depth;
#ifdef DEBUG
   bool highlight;               /* the current culling node */
#endif

   UINT32 viewport_addresses[MAX_VIEWPORTS];
   viewport_t *viewports;        /* of the current priority */
   unsigned num_viewports, max_viewports;
   model_cache_t vrom_cache;
   model_cache_t poly_cache;
   gl_vertex_t *local[NUM_STATES];     /* vertices of the model being decoded */
   unsigned num_local[NUM_STATES];

   /* Textures */
   UINT8 *texels;                /* RGBA, of the texture being decoded */
   UINT8 byte_formats[NUM_FORMATS][256][4];  /* what the bytes of 8-bit formats are */
   sheet_t *sheets;
   sheet_t *format_sheets[NUM_FORMATS];
   unsigned num_sheets;
   unsigned num_maps;
   GLuint maps[LEGACY3D_MAX_TEXTURE_MAPS];
   unsigned num_uploads;         /* changes to the texture RAM */

   GLuint program;
   GLint uniforms[NUM_UNIFORMS];
   GLint attributes[NUM_ATTRIBUTES];

   bool block_culling;
   bool vertex_error, model_error;     /* reported in this frame */
   bool ready;                   /* the OpenGL objects are all there */
} legacy3d_t;

/******************************************************************************
 Shaders
******************************************************************************/

static const char *const vertex_shader[] = {
   "#version 100\n",
   "precision highp float;\n",
   "\n",
   "// Global uniforms\n",
   "uniform mat4  modelViewMatrix;   // model -> view space matrix\n",
   "uniform mat4  projectionMatrix;  // view space -> screen space matrix\n",
   "uniform vec3  lighting[2];       // lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)\n",
   "uniform vec4  spotEllipse;       // spotlight ellipse position: .x=X position (normalized device coordinates), .y=Y position, .z=half-width, .w=half-height)\n",
   "uniform vec2  spotRange;         // spotlight Z range: .x=start (viewspace coordinates), .y=limit\n",
   "uniform vec3  spotColor;         // spotlight RGB color\n",
   "uniform float fogDensity;        // was gl_Fog.density\n",
   "uniform float fogStart;          // was gl_Fog.start\n",
   "\n",
   "// Vertex attributes that used to arrive through the fixed pipeline\n",
   "attribute vec4  inVertex;        // was gl_Vertex\n",
   "attribute vec3  inNormal;        // was gl_Normal\n",
   "attribute vec3  inColor;         // was gl_Color\n",
   "attribute vec2  inTexCoord;      // was gl_MultiTexCoord0\n",
   "\n",
   "// Custom vertex attributes\n",
   "attribute vec4  subTexture;      // .x=texture X, .y=texture Y, .z=texture width, .w=texture height (all in texels)\n",
   "attribute vec4  texParams;       // .x=texture enable (if 1, else 0), .y=use transparency (if >=0), .z=U wrap mode (1=mirror, 0=repeat), .w=V wrap mode\n",
   "attribute float texFormat;       // T1RGB5 contour texture (if > 0)\n",
   "attribute float texMap;          // texture map number\n",
   "attribute float transLevel;      // translucence level, 0.0 (transparent) to 1.0 (opaque). if less than 1.0, replace alpha value\n",
   "attribute float lightEnable;     // lighting enabled (1.0) or luminous (0.0), drawn at full intensity\n",
   "attribute float specular;        // specular coefficient (0.0 if disabled)\n",
   "attribute float shininess;       // specular shininess\n",
   "attribute float fogIntensity;    // fog intensity (1.0, full fog effect, 0.0, no fog)\n",
   "\n",
   "// Custom outputs to fragment shader\n",
   "varying vec4   fsColor;          // was gl_FrontColor\n",
   "varying vec4   fsTexCoord;       // was gl_TexCoord[0]\n",
   "varying vec4   fsSubTexture;\n",
   "varying vec4   fsTexParams;\n",
   "varying float  fsTexFormat;\n",
   "varying float  fsTexMap;\n",
   "varying float  fsTransLevel;\n",
   "varying vec3   fsLightIntensity; // total light intensity for this vertex\n",
   "varying float  fsSpecularTerm;   // specular light term (additive)\n",
   "varying float  fsFogFactor;      // fog factor\n",
   "varying float  fsViewZ;\n",
   "\n",
   "// Gets the 3x3 matrix out of a 4x4 (because mat3(mat4matrix) does not work on ATI!)\n",
   "mat3 GetLinearPart( mat4 m )\n",
   "{\n",
   "  mat3 result;\n",
   "\n",
   "  result[0][0] = m[0][0];\n",
   "  result[0][1] = m[0][1];\n",
   "  result[0][2] = m[0][2];\n",
   "\n",
   "  result[1][0] = m[1][0];\n",
   "  result[1][1] = m[1][1];\n",
   "  result[1][2] = m[1][2];\n",
   "\n",
   "  result[2][0] = m[2][0];\n",
   "  result[2][1] = m[2][1];\n",
   "  result[2][2] = m[2][2];\n",
   "\n",
   "  return result;\n",
   "}\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "  vec3  viewVertex;  // vertex coordinates in view space\n",
   "  vec3  viewNormal;  // vertex normal in view space\n",
   "  vec3  sunVector;   // sun lighting vector (as reflecting away from vertex)\n",
   "  float sunFactor;   // sun light projection along vertex normal (0.0 to 1.0)\n",
   "  vec3  halfway;\n",
   "  float specFactor;\n",
   "\n",
   "  // Transform vertex\n",
   "  gl_Position = projectionMatrix * modelViewMatrix * inVertex;\n",
   "  viewVertex = vec3(modelViewMatrix * inVertex);\n",
   "\n",
   "  /*\n",
   "   * Modulation\n",
   "   *\n",
   "    * Polygon color serves as material color (modulating the light intensity)\n",
   "   * for textured polygons. The fragment shader will ignore (overwrite) the\n",
   "   * the color passed to it if the fragment is textured.\n",
   "   *\n",
   "   * Untextured fragments must be set to the polygon color and the light\n",
   "   * intensity is initialized to 1.0 here. Alpha must be set to 1.0 because\n",
   "   * the fragment shader multiplies it by the polygon translucency setting.\n",
   "   *\n",
   "   * TO-DO: Does OpenGL set alpha to 1.0 by default if no alpha is specified\n",
   "   * for the vertex? If so, we can remove that line from here.\n",
   "   */\n",
   "\n",
   "  fsColor = vec4(inColor, 1.0);  // untextured polygons will use this\n",
   "  fsLightIntensity = vec3(1.0,1.0,1.0);\n",
   "  if (texParams.x > 0.5)    // textured\n",
   "    fsLightIntensity *= inColor.rgb;\n",
   "\n",
   "  /*\n",
   "    * Sun Light\n",
   "   *\n",
   "   * Parallel light source and ambient lighting are only applied for non-\n",
   "   * luminous polygons.\n",
   "    */\n",
   "  fsSpecularTerm = 0.0;\n",
   "  if (lightEnable > 0.5)  // not luminous\n",
   "  {\n",
   "    // Normal -> view space\n",
   "    viewNormal = normalize(GetLinearPart(modelViewMatrix)*inNormal);\n",
   "\n",
   "    // Real3D -> OpenGL view space convention (TO-DO: do this outside of shader)\n",
   "    sunVector = lighting[0]*vec3(1.0,-1.0,-1.0);\n",
   "\n",
   "    // Compute diffuse factor for sunlight\n",
   "    sunFactor = max(dot(sunVector,viewNormal),0.0);\n",
   "\n",
   "    // Total light intensity: sum of all components\n",
   "    fsLightIntensity *= min(1.0,(sunFactor*lighting[1].x+lighting[1].y));\n",
   "\n",
   "    /*\n",
   "     * Specular Lighting\n",
   "     *\n",
   "     * The specular term is treated similarly to the \"separate specular\n",
   "     * color\" functionality of OpenGL: it is added as a highlight in the\n",
   "     * fragment shader. This allows even black textures to be lit.\n",
   "     *\n",
   "     * TO-DO: Ambient intensity viewport parameter is known but what about\n",
   "     * the intensity of the specular term? Always applied with full\n",
   "     * intensity here but this is unlikely to be correct.\n",
   "     */\n",
   "     if (shininess >= 0.0)\n",
   "     {\n",
   "       // Standard specular lighting equation\n",
   "       if (sunFactor > 0.0)\n",
   "       {\n",
   "         vec3 V = normalize(-viewVertex);\n",
   "         vec3 H = normalize(sunVector+V);	// halfway vector\n",
   "         fsSpecularTerm = specular*pow(max(dot(viewNormal,H),0.0),shininess);\n",
   "\n",
   "         // Phong formula\n",
   "         // vec3 R = normalize(2.0*dot(sunVector,viewNormal)*viewNormal - sunVector);\n",
   "         // vec3 V = normalize(-viewVertex);\n",
   "         // fsSpecularTerm = lighting[1].x * specular * pow(max(dot(R,V),0.0),4.);\n",
   "\n",
   "         //\n",
   "         // This looks decent in Scud Race attract mode. It is directionally\n",
   "         // correct (highlights appear in the right places under the same\n",
   "         // conditions as the actual game). In game play, it no longer works.\n",
   "         // This is loosely based on the Model 2 formula, which is:\n",
   "         //\n",
   "         //    s = 2*dot(light, normal)*normal.z - light.z\n",
   "         //\n",
   "         // float dot1 = dot(sunVector, viewNormal);\n",
   "         // float s = dot1*viewNormal.z;\n",
   "         // fsSpecularTerm =specular * pow(max(s, 0.0), 2.);\n",
   "         //\n",
   "       }\n",
   "\n",
   "       /*\n",
   "       vec3 V = normalize(-viewVertex);\n",
   "       vec3 H = normalize(sunVector+V);	// halfway vector\n",
   "       float s = max(10.0,64.0-shininess);	// seems to look nice, but probably not correct\n",
   "       fsSpecularTerm = pow(max(dot(viewNormal,H),0.0),s);\n",
   "       if (sunFactor <= 0.0) fsSpecularTerm = 0.0;\n",
   "       */\n",
   "\n",
   "       // Faster approximation\n",
   "       //float temp = max(dot(viewNormal,H),0.0);\n",
   "       //float s = 64.0-shininess;\n",
   "       //fsSpecularTerm = temp/(s-temp*s+temp);\n",
   "\n",
   "       // Phong formula\n",
   "       //vec3 R = normalize(2.0*dot(sunVector,viewNormal)*viewNormal - sunVector);\n",
   "       //vec3 V = normalize(-viewVertex);\n",
   "       //float s = max(2.0,64.0-shininess);\n",
   "       //fsSpecularTerm = pow(max(dot(R,V),0.0),s);\n",
   "     }\n",
   "  }\n",
   "\n",
   "  // Fog\n",
   "  float z = length(viewVertex);\n",
   "  fsFogFactor = fogIntensity*clamp(fogStart+z*fogDensity, 0.0, 1.0);\n",
   "\n",
   "  // Pass viewspace Z coordinate (for spotlight)\n",
   "  fsViewZ = -viewVertex.z;  // convert Z from GL->Real3D convention (want +Z to be further into screen)\n",
   "\n",
   "  // Pass remaining parameters to fragment shader\n",
   "  fsTexCoord = vec4(inTexCoord, 0.0, 1.0);\n",
   "  fsSubTexture = subTexture;\n",
   "  fsTexParams = texParams;\n",
   "  fsTransLevel = transLevel;\n",
   "  fsTexFormat = texFormat;\n",
   "  fsTexMap = texMap;\n",
   "}\n",
};

/* One sheet for all texture formats */
static const char *const fragment_shader[] = {
   "#version 100\n",
   "precision highp float;\n",
   "\n",
   "// Global uniforms\n",
   "uniform sampler2D  textureMap; // complete texture map, 2048x2048 texels\n",
   "uniform vec4    spotEllipse;   // spotlight ellipse position: .x=X position (screen coordinates), .y=Y position, .z=half-width, .w=half-height)\n",
   "uniform vec2    spotRange;     // spotlight Z range: .x=start (viewspace coordinates), .y=limit\n",
   "uniform vec3    spotColor;     // spotlight RGB color\n",
   "uniform vec3    lighting[2];   // lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)\n",
   "uniform float    mapSize;      // texture map size (2048,4096,6144 etc)\n",
   "uniform vec3    fogColor;      // was gl_Fog.color\n",
   "\n",
   "// Inputs from vertex shader\n",
   "varying vec4    fsColor;       // was gl_Color (interpolated gl_FrontColor)\n",
   "varying vec4    fsTexCoord;    // was gl_TexCoord[0]\n",
   "varying vec4    fsSubTexture;  // .x=texture X, .y=texture Y, .z=texture width, .w=texture height (all in texels)\n",
   "varying vec4    fsTexParams;   // .x=texture enable (if 1, else 0), .y=use transparency (if > 0), .z=U wrap mode (1=mirror, 0=repeat), .w=V wrap mode\n",
   "varying float    fsTexFormat;  // T1RGB5 contour texture (if > 0)\n",
   "varying float    fsTexMap;     // texture map number\n",
   "varying float    fsTransLevel; // translucence level, 0.0 (transparent) to 1.0 (opaque)\n",
   "varying vec3    fsLightIntensity;  // lighting intensity\n",
   "varying float    fsSpecularTerm;   // specular highlight\n",
   "varying float    fsFogFactor;  // fog factor\n",
   "varying float    fsViewZ;      // Z distance to fragment from viewpoint at origin\n",
   "\n",
   "/*\n",
   " * WrapTexelCoords():\n",
   " *\n",
   " * Computes the normalized OpenGL S,T coordinates within the 2048x2048 texture\n",
   " * sheet, taking into account wrapping behavior.\n",
   " *\n",
   " * Computing normalized OpenGL texture coordinates (0 to 1) within the\n",
   " * Real3D texture sheet:\n",
   " *\n",
   " * If the texture is not mirrored, we simply have to clamp the\n",
   " * coordinates to fit within the texture dimensions, add the texture\n",
   " * X, Y position to select the appropriate one, and normalize by 2048\n",
   " * (the dimensions of the Real3D texture sheet).\n",
   " *\n",
   " *    = [(u,v)%(w,h)+(x,y)]/(2048,2048)\n",
   " *\n",
   " * If mirroring is enabled, textures are mirrored every odd multiple of\n",
   " * the original texture. To detect whether we are in an odd multiple,\n",
   " * simply divide the coordinate by the texture dimension and check\n",
   " * whether the result is odd. Then, clamp the coordinates as before but\n",
   " * subtract from the last texel to mirror them:\n",
   " *\n",
   " *     = [M*((w-1,h-1)-(u,v)%(w,h)) + (1-M)*(u,v)%(w,h) + (x,y)]/(2048,2048)\n",
   " *    where M is 1.0 if the texture must be mirrored.\n",
   " *\n",
   " * As an optimization, this function computes TWO texture coordinates\n",
   " * simultaneously. The first is texCoord.xy, the second is in .zw. The other\n",
   " * parameters must have .xy = .zw.\n",
   " */\n",
   "vec4 WrapTexelCoords(vec4 texCoord, vec4 texOffset, vec4 texSize, vec4 mirrorEnable)\n",
   "{\n",
   "  vec4  clampedCoord, mirror, glTexCoord;\n",
   "\n",
   "  clampedCoord = mod(texCoord,texSize);            // clamp coordinates to within texture size\n",
   "  mirror = mirrorEnable * mod(floor(texCoord/texSize),2.0);  // whether this texel needs to be mirrored\n",
   "\n",
   "  glTexCoord = (  mirror*(texSize-clampedCoord) +\n",
   "          (vec4(1.0,1.0,1.0,1.0)-mirror)*clampedCoord +\n",
   "          texOffset\n",
   "         ) / mapSize;\n",
   "  return glTexCoord;\n",
   "}\n",
   "\n",
   "/*\n",
   " * main():\n",
   " *\n",
   " * Fragment shader entry point.\n",
   " */\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "  vec4  uv_top, uv_bot, c[4];\n",
   "  vec2  r;\n",
   "  vec4  fragColor;\n",
   "  vec2  ellipse;\n",
   "  vec3  lightIntensity;\n",
   "  float  insideSpot;\n",
   "  int    x;\n",
   "\n",
   "  // Get polygon color for untextured polygons (textured polygons will overwrite)\n",
   "  if (fsTexParams.x < 0.5)\n",
   "    fragColor = fsColor;\n",
   "  else\n",
   "  // Textured polygons: set fragment color to texel value\n",
   "  {\n",
   "    /*\n",
   "     * Bilinear Filtering\n",
   "     *\n",
   "     * In order to get this working on ATI, the number of operations is\n",
   "     * reduced by putting everything into vec4s. uv_top holds the UV\n",
   "     * coordinates for the top two texels (.xy=left, .zw=right) and uv_bot\n",
   "     * is for the lower two.\n",
   "     */\n",
   "\n",
   "    // Compute fractional blending factor, r, and lower left corner of texel 0\n",
   "    uv_bot.xy = fsTexCoord.st-vec2(0.5,0.5); // move into the lower left blending texel\n",
   "    r = uv_bot.xy-floor(uv_bot.xy);              // fractional part\n",
   "    uv_bot.xy = floor(uv_bot.xy);                // integral part\n",
   "\n",
   "    // Compute texel coordinates\n",
   "    uv_bot.xy += vec2(0.5,0.5);  // offset to center of pixel (should not be needed but it fixes a lot of glitches, esp. on Nvidia)\n",
   "    uv_bot.zw = uv_bot.xy + vec2(1.0,0.0);      // compute coordinates of the other three neighbors\n",
   "    uv_top = uv_bot + vec4(0.0,1.0,0.0,1.0);\n",
   "\n",
   "    // Compute the properly wrapped texel coordinates\n",
   "    uv_top = WrapTexelCoords(uv_top,vec4(fsSubTexture.xy,fsSubTexture.xy),vec4(fsSubTexture.zw,fsSubTexture.zw), vec4(fsTexParams.zw,fsTexParams.zw));\n",
   "    uv_bot = WrapTexelCoords(uv_bot,vec4(fsSubTexture.xy,fsSubTexture.xy),vec4(fsSubTexture.zw,fsSubTexture.zw), vec4(fsTexParams.zw,fsTexParams.zw));\n",
   "\n",
   "    // Fetch the texels\n",
   "    c[0]=texture2D(textureMap,uv_bot.xy);  // bottom-left (base texel)\n",
   "    c[1]=texture2D(textureMap,uv_bot.zw);  // bottom-right\n",
   "    c[2]=texture2D(textureMap,uv_top.xy);  // top-left\n",
   "    c[3]=texture2D(textureMap,uv_top.zw);  // top-right\n",
   "\n",
   "    // Interpolate texels and blend result with material color to determine final (unlit) fragment color\n",
   "    // fragColor = (c[0]*(1.0-r.s)*(1.0-r.t) + c[1]*r.s*(1.0-r.t) + c[2]*(1.0-r.s)*r.t + c[3]*r.s*r.t);\n",
   "    // Faster method:\n",
   "    c[0] += (c[1]-c[0])*r.s;           // 2 alu\n",
   "    c[2] += (c[3]-c[2])*r.s;           // 2 alu\n",
   "    fragColor = c[0]+(c[2]-c[0])*r.t;  //2 alu\n",
   "\n",
   "    /*\n",
   "     * T1RGB5:\n",
   "     *\n",
   "     * The transparency bit determines whether to discard pixels (if set).\n",
   "     * What is unknown is how this bit behaves when interpolated. OpenGL\n",
   "     * processes it as an alpha value, so it might concievably be blended\n",
   "     * with neighbors. Here, an arbitrary threshold is chosen.\n",
   "     *\n",
   "     * To-do: blending could probably enabled and this would work even\n",
   "     * better with a hard threshold.\n",
   "     *\n",
   "     * Countour processing also seems to be enabled for RGBA4 textures.\n",
   "     * When the alpha value is 0.0 (or close), pixels are discarded\n",
   "     * entirely.\n",
   "     */\n",
   "    if (fsTexParams.y > 0.5)  // contour processing enabled\n",
   "    {\n",
   "      if (fragColor.a < 0.01)  // discard anything with alpha == 0\n",
   "        discard;\n",
   "    }\n",
   "\n",
   "    // If contour texture and not discarded, force alpha to 1.0 because will later be modified by polygon translucency\n",
   "    if (fsTexFormat < 0.5)    // contour (T1RGB5) texture\n",
   "      fragColor.a = 1.0;\n",
   "  }\n",
   "\n",
   "  // Compute spotlight and apply lighting\n",
   "  ellipse = (gl_FragCoord.xy-spotEllipse.xy)/spotEllipse.zw;\n",
   "  insideSpot = dot(ellipse,ellipse);\n",
   "  if ((insideSpot <= 1.0) &&  (fsViewZ>=spotRange.x) && (fsViewZ<spotRange.y))\n",
   "    lightIntensity = fsLightIntensity+(1.0-insideSpot)*spotColor;\n",
   "  else\n",
   "    lightIntensity = fsLightIntensity;\n",
   "  fragColor.rgb *= lightIntensity;\n",
   "  fragColor.rgb += vec3(fsSpecularTerm,fsSpecularTerm,fsSpecularTerm);\n",
   "\n",
   "  // Translucency (modulates existing alpha channel for RGBA4 texels)\n",
   "  fragColor.a *= fsTransLevel;\n",
   "\n",
   "  // Apply fog\n",
   "  fragColor.rgb = mix(fragColor.rgb, fogColor.rgb, fsFogFactor);\n",
   "\n",
   "  // Store final color\n",
   "  gl_FragColor = fragColor;\n",
   "}\n",
};

/* One for each of the eight */
static const char *const fragment_shader_multi[] = {
   "#version 100\n",
   "precision highp float;\n",
   "\n",
   "// Global uniforms\n",
   "uniform sampler2D  textureMap0;    // complete texture map (fmt 0), 2048x2048 texels\n",
   "uniform sampler2D  textureMap1;    // complete texture map (fmt 1), 2048x2048 texels\n",
   "uniform sampler2D  textureMap2;    // complete texture map (fmt 2), 2048x2048 texels\n",
   "uniform sampler2D  textureMap3;    // complete texture map (fmt 3), 2048x2048 texels\n",
   "uniform sampler2D  textureMap4;    // complete texture map (fmt 4), 2048x2048 texels\n",
   "uniform sampler2D  textureMap5;    // complete texture map (fmt 5), 2048x2048 texels\n",
   "uniform sampler2D  textureMap6;    // complete texture map (fmt 6), 2048x2048 texels\n",
   "uniform sampler2D  textureMap7;    // complete texture map (fmt 7), 2048x2048 texels\n",
   "uniform vec4       spotEllipse;    // spotlight ellipse position: .x=X position (screen coordinates), .y=Y position, .z=half-width, .w=half-height)\n",
   "uniform vec2       spotRange;      // spotlight Z range: .x=start (viewspace coordinates), .y=limit\n",
   "uniform vec3       spotColor;      // spotlight RGB color\n",
   "uniform vec3       lighting[2];    // lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)\n",
   "uniform float      mapSize;        // texture map size (2048,4096,6144 etc)\n",
   "uniform vec3       fogColor;       // was gl_Fog.color\n",
   "\n",
   "// Inputs from vertex shader\n",
   "varying vec4    fsColor;       // was gl_Color (interpolated gl_FrontColor)\n",
   "varying vec4    fsTexCoord;    // was gl_TexCoord[0]\n",
   "varying vec4   fsSubTexture;       // .x=texture X, .y=texture Y, .z=texture width, .w=texture height (all in texels)\n",
   "varying vec4   fsTexParams;        // .x=texture enable (if 1, else 0), .y=use transparency (if > 0), .z=U wrap mode (1=mirror, 0=repeat), .w=V wrap mode\n",
   "varying float  fsTexFormat;        // T1RGB5 contour texture (if > 0)\n",
   "varying float  fsTexMap;           // texture map number\n",
   "varying float  fsTransLevel;       // translucence level, 0.0 (transparent) to 1.0 (opaque)\n",
   "varying vec3   fsLightIntensity;   // lighting intensity\n",
   "varying float  fsSpecularTerm;     // specular highlight\n",
   "varying float  fsFogFactor;        // fog factor\n",
   "varying float  fsViewZ;            // Z distance to fragment from viewpoint at origin\n",
   "\n",
   "/*\n",
   " * WrapTexelCoords():\n",
   " *\n",
   " * Computes the normalized OpenGL S,T coordinates within the 2048x2048 texture\n",
   " * sheet, taking into account wrapping behavior.\n",
   " *\n",
   " * Computing normalized OpenGL texture coordinates (0 to 1) within the\n",
   " * Real3D texture sheet:\n",
   " *\n",
   " * If the texture is not mirrored, we simply have to clamp the\n",
   " * coordinates to fit within the texture dimensions, add the texture\n",
   " * X, Y position to select the appropriate one, and normalize by 2048\n",
   " * (the dimensions of the Real3D texture sheet).\n",
   " *\n",
   " *    = [(u,v)%(w,h)+(x,y)]/(2048,2048)\n",
   " *\n",
   " * If mirroring is enabled, textures are mirrored every odd multiple of\n",
   " * the original texture. To detect whether we are in an odd multiple,\n",
   " * simply divide the coordinate by the texture dimension and check\n",
   " * whether the result is odd. Then, clamp the coordinates as before but\n",
   " * subtract from the last texel to mirror them:\n",
   " *\n",
   " *     = [M*((w-1,h-1)-(u,v)%(w,h)) + (1-M)*(u,v)%(w,h) + (x,y)]/(2048,2048)\n",
   " *    where M is 1.0 if the texture must be mirrored.\n",
   " *\n",
   " * As an optimization, this function computes TWO texture coordinates\n",
   " * simultaneously. The first is texCoord.xy, the second is in .zw. The other\n",
   " * parameters must have .xy = .zw.\n",
   " */\n",
   "vec4 WrapTexelCoords(vec4 texCoord, vec4 texOffset, vec4 texSize, vec4 mirrorEnable)\n",
   "{\n",
   "  vec4  clampedCoord, mirror, glTexCoord;\n",
   "\n",
   "  clampedCoord = mod(texCoord,texSize);                      // clamp coordinates to within texture size\n",
   "  mirror = mirrorEnable * mod(floor(texCoord/texSize),2.0);  // whether this texel needs to be mirrored\n",
   "\n",
   "  glTexCoord = (  mirror*(texSize-clampedCoord) +\n",
   "          (vec4(1.0,1.0,1.0,1.0)-mirror)*clampedCoord +\n",
   "          texOffset\n",
   "         ) / mapSize;\n",
   "  return glTexCoord;\n",
   "}\n",
   "\n",
   "/*\n",
   " * main():\n",
   " *\n",
   " * Fragment shader entry point.\n",
   " */\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "  vec4  uv_top, uv_bot, c[4];\n",
   "  vec2  r;\n",
   "  vec4  fragColor;\n",
   "  vec2  ellipse;\n",
   "  vec3  lightIntensity;\n",
   "  float  insideSpot;\n",
   "  int    x;\n",
   "\n",
   "  // Get polygon color for untextured polygons (textured polygons will overwrite)\n",
   "  if (fsTexParams.x < 0.5)\n",
   "    fragColor = fsColor;\n",
   "  else\n",
   "  // Textured polygons: set fragment color to texel value\n",
   "  {\n",
   "    /*\n",
   "     * Bilinear Filtering\n",
   "     *\n",
   "     * In order to get this working on ATI, the number of operations is\n",
   "     * reduced by putting everything into vec4s. uv_top holds the UV\n",
   "     * coordinates for the top two texels (.xy=left, .zw=right) and uv_bot\n",
   "     * is for the lower two.\n",
   "     */\n",
   "\n",
   "    // Compute fractional blending factor, r, and lower left corner of texel 0\n",
   "    uv_bot.xy = fsTexCoord.st-vec2(0.5,0.5); // move into the lower left blending texel\n",
   "    r = uv_bot.xy-floor(uv_bot.xy);              // fractional part\n",
   "    uv_bot.xy = floor(uv_bot.xy);                // integral part\n",
   "\n",
   "    // Compute texel coordinates\n",
   "    uv_bot.xy += vec2(0.5,0.5);                  // offset to center of pixel (should not be needed but it fixes a lot of glitches, esp. on Nvidia)\n",
   "    uv_bot.zw = uv_bot.xy + vec2(1.0,0.0);       // compute coordinates of the other three neighbors\n",
   "    uv_top = uv_bot + vec4(0.0,1.0,0.0,1.0);\n",
   "\n",
   "    // Compute the properly wrapped texel coordinates\n",
   "    uv_top = WrapTexelCoords(uv_top,vec4(fsSubTexture.xy,fsSubTexture.xy),vec4(fsSubTexture.zw,fsSubTexture.zw), vec4(fsTexParams.zw,fsTexParams.zw));\n",
   "    uv_bot = WrapTexelCoords(uv_bot,vec4(fsSubTexture.xy,fsSubTexture.xy),vec4(fsSubTexture.zw,fsSubTexture.zw), vec4(fsTexParams.zw,fsTexParams.zw));\n",
   "\n",
   "    // Fetch the texels from the given texture map\n",
   "    if (fsTexMap < 0.5)  {\n",
   "      c[0]=texture2D(textureMap0, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap0, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap0, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap0, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 1.5) {\n",
   "      c[0]=texture2D(textureMap1, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap1, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap1, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap1, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 2.5) {\n",
   "      c[0]=texture2D(textureMap2, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap2, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap2, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap2, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 3.5) {\n",
   "      c[0]=texture2D(textureMap3, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap3, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap3, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap3, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 4.5) {\n",
   "      c[0]=texture2D(textureMap4, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap4, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap4, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap4, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 5.5) {\n",
   "      c[0]=texture2D(textureMap5, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap5, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap5, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap5, uv_top.zw);       // top-right\n",
   "    } else if (fsTexMap < 6.5) {\n",
   "      c[0]=texture2D(textureMap6, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap6, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap6, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap6, uv_top.zw);       // top-right\n",
   "    } else {\n",
   "      c[0]=texture2D(textureMap7, uv_bot.xy);       // bottom-left (base texel)\n",
   "      c[1]=texture2D(textureMap7, uv_bot.zw);       // bottom-right\n",
   "      c[2]=texture2D(textureMap7, uv_top.xy);       // top-left\n",
   "      c[3]=texture2D(textureMap7, uv_top.zw);       // top-right\n",
   "    }\n",
   "\n",
   "    // Interpolate texels and blend result with material color to determine final (unlit) fragment color\n",
   "    // fragColor = (c[0]*(1.0-r.s)*(1.0-r.t) + c[1]*r.s*(1.0-r.t) + c[2]*(1.0-r.s)*r.t + c[3]*r.s*r.t);\n",
   "    // Faster method:\n",
   "    c[0] += (c[1]-c[0])*r.s;           // 2 alu\n",
   "    c[2] += (c[3]-c[2])*r.s;           // 2 alu\n",
   "    fragColor = c[0]+(c[2]-c[0])*r.t;  // 2 alu\n",
   "\n",
   "    /*\n",
   "     * T1RGB5:\n",
   "     *\n",
   "     * The transparency bit determines whether to discard pixels (if set).\n",
   "     * What is unknown is how this bit behaves when interpolated. OpenGL\n",
   "     * processes it as an alpha value, so it might concievably be blended\n",
   "     * with neighbors. Here, an arbitrary threshold is chosen.\n",
   "     *\n",
   "     * To-do: blending could probably enabled and this would work even\n",
   "     * better with a hard threshold.\n",
   "     *\n",
   "     * Countour processing also seems to be enabled for RGBA4 textures.\n",
   "     * When the alpha value is 0.0 (or close), pixels are discarded\n",
   "     * entirely.\n",
   "     */\n",
   "    if (fsTexParams.y > 0.5)  // contour processing enabled\n",
   "    {\n",
   "      if (fragColor.a < 0.01)  // discard anything with alpha == 0\n",
   "        discard;\n",
   "    }\n",
   "\n",
   "    // If contour texture and not discarded, force alpha to 1.0 because will later be modified by polygon translucency\n",
   "    if (fsTexFormat < 0.5)    // contour (T1RGB5) texture map\n",
   "      fragColor.a = 1.0;\n",
   "  }\n",
   "\n",
   "  // Compute spotlight and apply lighting\n",
   "  ellipse = (gl_FragCoord.xy-spotEllipse.xy)/spotEllipse.zw;\n",
   "  insideSpot = dot(ellipse,ellipse);\n",
   "  if ((insideSpot <= 1.0) &&  (fsViewZ>=spotRange.x) && (fsViewZ<spotRange.y))\n",
   "    lightIntensity = fsLightIntensity+(1.0-insideSpot)*spotColor;\n",
   "  else\n",
   "    lightIntensity = fsLightIntensity;\n",
   "  fragColor.rgb *= lightIntensity;\n",
   "  fragColor.rgb += vec3(fsSpecularTerm,fsSpecularTerm,fsSpecularTerm);\n",
   "\n",
   "  // Translucency (modulates existing alpha channel for RGBA4 texels)\n",
   "  fragColor.a *= fsTransLevel;\n",
   "\n",
   "  // Apply fog\n",
   "  fragColor.rgb = mix(fragColor.rgb, fogColor.rgb, fsFogFactor);\n",
   "\n",
   "  // Store final color\n",
   "  gl_FragColor = fragColor;\n",
   "}\n",
};

/******************************************************************************
 Helpers
******************************************************************************/

static float float_of(UINT32 bits)
{
   union { UINT32 bits; float value; } u;

   u.bits = bits;
   return u.value;
}

static bool is_finite(UINT32 bits)
{
   return (bits & 0x7F800000) != 0x7F800000;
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

/* Real3D addresses, in words */
static const UINT32 *culling_address(const legacy3d_t *r, UINT32 address)
{
   address &= 0x00FFFFFF;
   if (address >= 0x800000 && address < 0x800000 + CULLING_RAM_HI_WORDS)
      return &r->culling_ram_hi[address & (CULLING_RAM_HI_WORDS - 1)];
   if (address < CULLING_RAM_LO_WORDS)
      return &r->culling_ram_lo[address];
   return NULL;
}

/******************************************************************************
 Textures
******************************************************************************/

/* What the bytes of 8-bit formats are. The others are 0 T1RGB5 and 7 RGBA4. */
static void init_byte_formats(legacy3d_t *r)
{
   unsigned i;

   for (i = 0; i < 256; i++)
   {
      const UINT8 high = (UINT8)((i >> 4) * 0x11);
      const UINT8 low  = (UINT8)((i & 0xF) * 0x11);
      UINT8 *a4l4      = r->byte_formats[1][i];
      UINT8 *l4a4      = r->byte_formats[2][i];
      UINT8 *l8        = r->byte_formats[5][i];

      a4l4[0] = a4l4[1] = a4l4[2] = low;
      a4l4[3] = high;
      l4a4[0] = l4a4[1] = l4a4[2] = high;
      l4a4[3] = low;
      l8[0] = l8[1] = l8[2] = (UINT8)i;
      l8[3] = i == 0xFF ? 0 : 255;
   }
   /* The same for the high bytes of texels */
   memcpy(r->byte_formats[3], r->byte_formats[1], sizeof(r->byte_formats[1]));
   memcpy(r->byte_formats[4], r->byte_formats[2], sizeof(r->byte_formats[2]));
   memcpy(r->byte_formats[6], r->byte_formats[5], sizeof(r->byte_formats[5]));
}

/* Makes sure that a texture is in the sheet of its format */
static void decode_texture(legacy3d_t *r, int format, int x, int y, int width, int height)
{
   sheet_t *sheet    = r->format_sheets[format];
   const UINT8 (*bytes)[4] = (const UINT8 (*)[4])r->byte_formats[format];
   const int shift   = format == 3 || format == 4 || format == 6 ? 8 : 0;
   const int columns = width / TILE_SIZE;
   UINT8 *out        = r->texels;
   int column, row;

   if (x + width > SHEET_SIZE || y + height > SHEET_SIZE || width > MAX_TEXTURE_SIZE || height > MAX_TEXTURE_SIZE)
      return;

   for (row = y / TILE_SIZE; row < (y + height) / TILE_SIZE; row++)
   {
      const UINT8 *tiles = &sheet->formats[row][x / TILE_SIZE];

      for (column = 0; column < columns && tiles[column] == format + 1; column++) { }
      if (column < columns)
         break;
   }
   if (row == (y + height) / TILE_SIZE)
      return;

   for (row = y; row < y + height; row++)
   {
      const UINT16 *texels = &r->texture_ram[row * SHEET_SIZE + x];

      if (format == 0)
      {
         for (column = 0; column < width; column++, out += 4)
         {
            const unsigned texel = texels[column];
            const unsigned red   = (texel >> 10) & 0x1F;
            const unsigned green = (texel >> 5) & 0x1F;
            const unsigned blue  = texel & 0x1F;

            out[0] = (UINT8)((red << 3) | (red >> 2));
            out[1] = (UINT8)((green << 3) | (green >> 2));
            out[2] = (UINT8)((blue << 3) | (blue >> 2));
            out[3] = (texel & 0x8000) ? 0 : 255;
         }
      }
      else if (format == 7)
      {
         for (column = 0; column < width; column++, out += 4)
         {
            const unsigned texel = texels[column];

            out[0] = (UINT8)((texel >> 12) * 0x11);
            out[1] = (UINT8)(((texel >> 8) & 0xF) * 0x11);
            out[2] = (UINT8)(((texel >> 4) & 0xF) * 0x11);
            out[3] = (UINT8)((texel & 0xF) * 0x11);
         }
      }
      else
      {
         for (column = 0; column < width; column++, out += 4)
            memcpy(out, bytes[(texels[column] >> shift) & 0xFF], 4);
      }
   }

   glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
   glActiveTexture((GLenum)(GL_TEXTURE0 + sheet->map));
   glBindTexture(GL_TEXTURE_2D, r->maps[sheet->map]);
   glTexSubImage2D(GL_TEXTURE_2D, 0, sheet->x + x, sheet->y + y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, r->texels);

   for (row = y / TILE_SIZE; row < (y + height) / TILE_SIZE; row++)
      memset(&sheet->formats[row][x / TILE_SIZE], format + 1, (size_t)columns);
}

/* A texture in 32 bits: 3 for its format and 6 for each of the others, which
 * are multiples of 32 */
static UINT32 texture_ref(int format, int x, int y, int width, int height)
{
   return ((UINT32)format << 24) | (((UINT32)x & 0x7E0) << 13) | (((UINT32)y & 0x7E0) << 7)
      | (((UINT32)width & 0x7E0) << 1) | (((UINT32)height & 0x7E0) >> 5);
}

static void decode_texture_ref(legacy3d_t *r, UINT32 ref)
{
   decode_texture(r, (int)(ref >> 24), (int)((ref >> 13) & 0x7E0), (int)((ref >> 7) & 0x7E0),
         (int)((ref >> 1) & 0x7E0), (int)((ref << 5) & 0x7E0));
}

/* Adds a texture to those of a model. False if there is no memory. */
static bool add_texture_ref(model_cache_t *cache, model_t *model, UINT32 ref)
{
   const UINT32 *refs = cache->textures + model->first_texture;
   unsigned i;

   /* Most likely it is one of the last */
   for (i = model->num_textures; i > 0; i--)
   {
      if (refs[i - 1] == ref)
         return true;
   }
   if (!reserve((void **)&cache->textures, &cache->max_textures, cache->num_textures + 1, sizeof(*cache->textures)))
      return false;
   cache->textures[cache->num_textures++] = ref;
   model->num_textures++;
   return true;
}

/* A rectangle of the texture RAM has changed */
static void legacy3d_upload_textures(void *object, unsigned level, unsigned x, unsigned y, unsigned width,
      unsigned height)
{
   legacy3d_t *r        = (legacy3d_t *)object;
   const unsigned first = x / TILE_SIZE;
   unsigned end_x       = (x + width + TILE_SIZE - 1) / TILE_SIZE;
   unsigned end_y       = (y + height + TILE_SIZE - 1) / TILE_SIZE;
   unsigned i, row;

   (void)level;
   if (end_x > SHEET_TILES)
      end_x = SHEET_TILES;
   if (end_y > SHEET_TILES)
      end_y = SHEET_TILES;
   if (first >= end_x)
      return;
   for (i = 0; i < r->num_sheets; i++)
   {
      for (row = y / TILE_SIZE; row < end_y; row++)
         memset(&r->sheets[i].formats[row][first], 0, end_x - first);
   }
   r->num_uploads++;
}

/******************************************************************************
 Decoding polygons
******************************************************************************/

/* The vertices that come with a polygon and are not shared */
static int poly_new_vertices(const UINT32 *h)
{
   static const UINT8 bits[16] = { 0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4 };

   const int count = ((h[0] & 0x40) ? 4 : 3) - bits[h[0] & 0xF];

   return count > 0 ? count : 0;
}

/* Whether a polygon lies before @end with all of its vertices */
static bool poly_in_bounds(const UINT32 *h, const UINT32 *end)
{
   if (end - h < POLY_HEADER_WORDS)
      return false;
   return end - h >= POLY_HEADER_WORDS + poly_new_vertices(h) * POLY_VERTEX_WORDS;
}

/* The polygon after another one, NULL if that was the last */
static const UINT32 *next_poly(const UINT32 *h, const UINT32 *end)
{
   if (h[1] & 4)
      return NULL;
   h += POLY_HEADER_WORDS + poly_new_vertices(h) * POLY_VERTEX_WORDS;
   return poly_in_bounds(h, end) ? h : NULL;
}

static int texture_x(const legacy3d_t *r, const UINT32 *h)
{
   const int x = (int)(32 * (((h[4] & 0x7F) << 1) | ((h[5] >> 7) & 1)));

   return (x + r->texture_offset.x) & 2047;
}

static int texture_y(const legacy3d_t *r, const UINT32 *h)
{
   const int y    = (int)(32 * (h[5] & 0x7F));
   const int bank = (int)((h[4] & 0x40) << 4);

   return ((y + r->texture_offset.y) & 1023) + (bank ^ r->texture_offset.bank);
}

/* Whether a polygon is drawn in the second round. (To do: does it matter if
 * texturing is enabled?) */
static enum poly_state poly_state(const UINT32 *h)
{
   switch ((h[6] >> 7) & 7)
   {
      case 1:                 /* interleaved A4L4 */
         return (h[6] & 2) ? STATE_ALPHA : STATE_NORMAL;
      case 3:
         return (h[6] & 4) ? STATE_ALPHA : STATE_NORMAL;
      case 4:                 /* L4A4 */
      case 7:                 /* RGBA4 */
         return STATE_ALPHA;
      default:
         return (h[6] & 0x00800000) ? STATE_NORMAL : STATE_ALPHA;
   }
}

/* Where the normals of a polygon's vertices come from */
enum normal_source
{
   NORMAL_NONE = 0,
   NORMAL_VERTEX,
   NORMAL_POLYGON
};

/* Sets what the vertices of a polygon have in common, and says how to do the
 * rest of them */
static enum normal_source setup_polygon(const legacy3d_t *r, const UINT32 *h, gl_vertex_t *v, bool *use_intensity)
{
   const int format           = (int)((h[6] >> 7) & 7);
   const sheet_t *sheet       = r->format_sheets[format];
   const bool textured        = (h[6] & 0x400) != 0;
   bool lighting              = (h[6] & 0x00010000) == 0;
   const bool fixed_shading   = (h[1] & 0x20) != 0;
   const bool smooth_shading  = (h[1] & 0x08) != 0;
   enum normal_source normals = NORMAL_NONE;

   memset(v, 0, sizeof(*v));
   *use_intensity = false;

   /*
    * Lighting and Color Modulation:
    *
    * It appears that there is a modulate bit which causes the polygon color
    * to be multiplied by texel colors. However, if polygons are luminous,
    * this appears to be disabled (not quite correct yet, though).
    *
    * Color Table
    * -----------
    * 1. Color table base is definitely at 0x400 for most games.
    * 2. There are two color indexes in header[4]. One between bits 31-20 and
    *    the other between bits 19-8. Sometimes they are set the same, sometimes
    *    they differ by 1. They must either be selectable or apply to different
    *    sides of the polygon. Indexed colors appear to be enabled by
    *    !(header[1]&2).
    * 3. Bits 19-8 are needed to make Daytona 2 lights blink. They also seem to
    *    work well for Scud Race.
    * 4. Two bits, header[4]&0x80 and header[3]&0x80, seem to affect color
    *    modulation (multiplication of RGB or indexed color value by texels).
    *    header[4] works best in Sega Rally 2 but header[3] works a bit better
    *    elsewhere.
    * 5. !(header[4]&0x80) is sufficient to get blinking lights to work in
    *    Daytona and also fixes shadows under the overpass (spiral turn) on the
    *    expert course. But, it makes the waterfalls on Scud's medium course too
    *    dark. The waterfalls have !(header[1]&2), which seems to indicate they
    *    use indexed colors, but they are too dark when used. header[3]&0x80 is
    *    0, which if interpreted as modulation off, makes waterfalls appear
    *    correctly. If !(header[4]&0x80) is used instead, it is enabled, and
    *    modulation fails. Blinking lights in Scud Race (medium, expert courses)
    *    seem to work with both.
    * 6. Forcing modulation to be enabled in color index mode does not seem to
    *    work because of the Scud Race waterfalls (they seem to dislike being
    *    modulated).
    * 7. A possibly important test case, in addition to waterfalls, are the red
    *    traffic cones at the start of the Desert course in Sega Rally 2's
    *    championship mode. When !header[4]&0x80 is used, colors are mostly
    *    correct, but cones are too dark. Need to investigate further.
    */

   /*
    * The translator map probably affects shading. It is used extensively in
    * LA Machineguns, where polygon colours and modulation would make
    * everything too dark. (To do: search for the map by looking for 128*4
    * byte block transfers? It may be in ROM, though...)
    * Polygons without a texture always have their colour.
    */
   if ((h[4] & 0x80) && textured)
      v->colour[0] = v->colour[1] = v->colour[2] = 1.0f;
   else
   {
      UINT32 colour = h[4] >> 8;

      if (!(h[1] & 2))        /* from the table */
         colour     = r->poly_ram[(r->colour_table + (colour & 0xFFF)) & (POLY_RAM_WORDS - 1)];
      v->colour[0]  = (float)((colour >> 16) & 0xFF) * (1.0f / 255.0f);
      v->colour[1]  = (float)((colour >> 8) & 0xFF) * (1.0f / 255.0f);
      v->colour[2]  = (float)(colour & 0xFF) * (1.0f / 255.0f);
   }

   /*
    * These observations are somewhat out of date now that we know the polygon
    * header layout from the Pro-1000 SDK. However, there are some important
    * regressions to keep an eye out for.
    *
    * Color Modulation Observations
    * -----------------------------
    *
    * Scud Race:
    *  - Skybox, airport terminal, aquarium tunnel: lighting disabled, textures enabled, RGB colors.
    *  - Waterfalls: lighting disabled, textures enabled, palettized colors.
    *  - Traffic lights: lighting disabled, textures enabled, palettized colors.
    *
    * Daytona 2:
    *  - Skybox, right (but not left) barrier under overpass on freeway spiral
    *    ramp: lighting disabled, textures enabled, RGB colors.
    *  - Traffic lights (course start): lighting disabled, textures enabled, palettized colors.
    *  - Traffic lights (expert course in city): lighting disabled, textures enabled, RGB colors.
    *  - MODULATION FOR TEXTURED POLYGONS ALWAYS WORKS (no discernable case where it should be
    *    disabled).
    *
    * Sega Rally 2:
    *  - Selection menu: lighting disabled, textures enabled, RGB colors -- MODULATION REQUIRED.
    *  - Skybox, trees: lighting disabled, textures enabled, RGB colors.
    *  - Cones: lighting enabled, textures disabled, RGB colors.
    *  - MODULATE=!(header[4]&0x80) WORKS
    *
    * Star Wars Trilogy:
    *  - HUD elements, lightsabers: lighting disabled, textures disabled, RGB colors.
    *
    * LA Machineguns:
    *  - Some (but not all!) scenery: lighting disabled.
    *  - Some scenergy: textures disabled.
    *  - Street (Last Vegas): palettized colors.
    *  - STREET MUST BE MODULATED, MOST SCENERY DOES NOT (MODULATE=!(header[4]&0x80) WORKS)
    *
    * Evidence seems to support the existence of a modulation setting that can
    * enable/disable modulation. No single bit that works for all games has been
    * identified but the best candidate is:
    *
    *  modulate = !(header[4]&0x80)  Step 2.x
    *  modulate = header[3]&0x80     Step 1.x
    *
    * But unfortunately, this still fails on most Scud Race geometry. It only
    * works for waterfalls. Totem poles and other items which lack lighting,
    * fail. Perhaps on Step 1.x, disabling lighting automatically disables
    * modulation? For now, we use this as a hack.
    *
    * BUGS:
    *  - Fighting Vipers 2 shadows are not black anymore.
    *  - More to follow...
    */

   if (lighting)
   {
      if (smooth_shading)
         normals        = fixed_shading ? NORMAL_NONE : NORMAL_VERTEX;
      else if (fixed_shading)
      {
         /* The pulsating colour of the street in LA Machineguns' Vegas needs
          * this. Lighting it too would break Scud Race's castle, though not
          * doing so breaks the Yosemite level of LA Machineguns. */
         *use_intensity = true;
         lighting       = false;
      }
      else
      {
         /* Occurs rarely. It can be seen in LA Machineguns (LA mission,
          * parking lot). A fixed shading intensity seems to be provided but
          * is presumably unused. */
         normals        = NORMAL_POLYGON;
      }
   }
   /*
    * Without lighting neither of the other two bits is known to matter:
    *
    *  - Smooth shading: the menu of Sega Rally 2, whose colours must be
    *    modulated. The blue flames of enemies and the flashing warheads of
    *    missiles in LA Machineguns, where only the latter need modulation.
    *    But these have the translator map enabled, like most of that game,
    *    which may compensate somehow.
    *  - Fixed shading: intensities are sometimes seen where the normals are
    *    (e.g., 0x3f,0,0), but often all three components are 0. Scud Race's
    *    waterfalls, the totem poles near them, orange guard rail lamps, sky
    *    and beginner level tunnels look correct without modulation: fixed
    *    shading and polygon colour are too dark, in any combination. Its
    *    blinking traffic signals and the blue arrow signs at the entrance to
    *    the Colosseum need modulation, whether colours are RGB or not.
    *  - Neither: a single untextured HUD triangle in Scud Race.
    */

   v->light_enable  = lighting ? 1.0f : 0.0f;
   if (h[0] & 0x80)           /* this seems to enable specular lighting */
   {
      v->specular   = (float)(h[0] >> 26) * (1.0f / 63.0f);
      v->shininess  = (float)(2 << ((h[6] >> 5) & 3));
   }
   else
      v->shininess  = -1.0f;

   v->translucence  = 1.0f;
   if (!(h[6] & 0x00800000))
   {
      v->translucence     = (float)((h[6] >> 18) & 0x1F) * (1.0f / 31.0f);
      /* The smoke of Sega Rally 2 is a lot of overlapping translucent RGBA4
       * polygons, which add up to opaque cones here. New3D keeps them light.
       * This factor about matches it. */
      if (format == 7 && (h[6] & 0x80000000))
         v->translucence *= 0.2f;
   }

   /* Apparently used for both luminous and shaded polygons. Only 4 bits seem
    * to be used? */
   v->fog_intensity = (float)((h[6] >> 11) & 0x1F) * (1.0f / 15.0f);

   v->texture[0]    = (float)(sheet->x + texture_x(r, h));
   v->texture[1]    = (float)(sheet->y + texture_y(r, h));
   v->texture[2]    = (float)(32 << ((h[3] >> 3) & 7));
   v->texture[3]    = (float)(32 << (h[3] & 7));
   v->tex_params[0] = textured ? 1.0f : 0.0f;
   /*
    * Contour processing. Any alpha value sufficiently close to 0 seems to
    * cause pixels to be discarded entirely on Model 3 (no modification of the
    * depth buffer). Strictly speaking, only T1RGB5 format textures are
    * "contour textures" (in Real3D lingo). It is enabled for alpha blended
    * texture formats as well in order to discard fully transparent pixels.
    * Interleaved A4L4 is not interpreted correctly, see Scud Race's clock tower.
    */
   v->tex_params[1] = (h[6] & 0x80000000) || format == 7 || (format == 1 && (h[6] & 2))
      || (format == 3 && (h[6] & 4)) ? 1.0f : -1.0f;
   v->tex_params[2] = (h[2] & 2) ? 1.0f : 0.0f;
   v->tex_params[3] = (h[2] & 1) ? 1.0f : 0.0f;
   v->tex_format    = (float)format;
   v->tex_map       = (float)sheet->map;

#ifdef DEBUG
   if (r->highlight || (r->config.highlight_poly_word >= 0
            && (h[r->config.highlight_poly_word] & r->config.highlight_poly_mask)))
   {
      v->colour[0]     = v->colour[2] = 0.0f;
      v->colour[1]     = 1.0f;
      v->light_enable  = 0.0f;
      v->tex_params[0] = 0.0f;
      v->tex_params[1] = 0.0f;
      v->fog_intensity = 0.0f;
      v->translucence  = 1.0f;
      v->shininess     = -1.0f;
   }
#endif
   return normals;
}

/* Adds a polygon to the local vertices. False if there is no room. */
static bool add_polygon(legacy3d_t *r, model_cache_t *cache, const UINT32 *h, const vertex_t *vertices,
      const float *normal)
{
   /* Front and back of the first triangle and, for a quad, of the second one */
   static const UINT8 orders[2][4][3] = {
      { { 0, 1, 2 }, { 2, 1, 0 }, { 0, 2, 3 }, { 0, 3, 2 } },     /* the vertices are clockwise */
      { { 2, 1, 0 }, { 0, 1, 2 }, { 0, 3, 2 }, { 0, 2, 3 } }
   };
   const enum poly_state state = poly_state(h);
   const bool double_sided     = (h[1] & 0x10) != 0;
   const int num_triangles     = (h[0] & 0x40) ? 4 : 2;
   const UINT8 (*order)[3];
   enum normal_source normals;
   gl_vertex_t common, *out;
   bool use_intensity;
   float a[3], b[3], cross[3];
   int i, j;

   if (r->num_local[state] + MAX_POLY_VERTICES >= NUM_LOCAL_VERTICES)
   {
      if (!r->vertex_error)
         ErrorLog("Overflow in local vertex buffer!");
      r->vertex_error = true;
      return false;
   }
   if (cache->num_vertices + r->num_local[STATE_NORMAL] + r->num_local[STATE_ALPHA] + MAX_POLY_VERTICES
         >= cache->max_vertices)
      return false;     /* time to start again with an empty cache */

   /*
    * Determines the winding from the cross product of two edges. The Real3D
    * culls back faces by the normal of the polygon, and has two-sided
    * polygons. If the cross product points the same way as that normal the
    * vertices are clockwise, otherwise they are reversed.
    *
    * This assumes that the Model 3's base coordinate system has a Z axis
    * (into the screen) of -1, like OpenGL. For some games (e.g., Lost World)
    * this is not the case. Assuming games consistently use the same type of
    * coordinate system matrix, it seems that inverting the whole dot product
    * when Z is positive helps. It has to do with using the correct Z
    * convention to identify a vector pointing toward or away from the screen.
    */
   for (i = 0; i < 3; i++)
   {
      a[i] = vertices[0].position[i] - vertices[1].position[i];
      b[i] = vertices[2].position[i] - vertices[1].position[i];
   }
   cross[0] = a[1] * b[2] - a[2] * b[1];
   cross[1] = a[2] * b[0] - a[0] * b[2];
   cross[2] = a[0] * b[1] - a[1] * b[0];
   order    = orders[r->z_sign * (cross[0] * normal[0] + cross[1] * normal[1] + cross[2] * normal[2]) >= 0.0f ? 0 : 1];

   normals  = setup_polygon(r, h, &common, &use_intensity);
   out      = r->local[state] + r->num_local[state];
   for (i = 0; i < num_triangles; i += double_sided ? 1 : 2)
   {
      const float side = (i & 1) ? -1.0f : 1.0f;

      for (j = 0; j < 3; j++, out++)
      {
         const vertex_t *v = &vertices[order[i][j]];

         *out = common;
         memcpy(out->position, v->position, sizeof(out->position));
         memcpy(out->tex_coord, v->tex_coord, sizeof(out->tex_coord));
         if (normals != NORMAL_NONE)
         {
            const float *n = normals == NORMAL_VERTEX ? v->normal : normal;

            out->normal[0] = n[0] * side;
            out->normal[1] = n[1] * side;
            out->normal[2] = n[2] * side;
         }
         if (use_intensity)
         {
            out->colour[0] *= v->intensity;
            out->colour[1] *= v->intensity;
            out->colour[2] *= v->intensity;
         }
      }
   }
   r->num_local[state] = (unsigned)(out - r->local[state]);
   return true;
}

static void decode_vertex(const legacy3d_t *r, vertex_t *v, const UINT32 *data, float uv_scale)
{
   float length;

   v->position[0]  = (float)((INT32)data[0] >> 8) * r->vertex_factor;
   v->position[1]  = (float)((INT32)data[1] >> 8) * r->vertex_factor;
   v->position[2]  = (float)((INT32)data[2] >> 8) * r->vertex_factor;
   v->normal[0]    = (float)(INT8)(data[0] & 0xFF);
   v->normal[1]    = (float)(INT8)(data[1] & 0xFF);
   v->normal[2]    = (float)(INT8)(data[2] & 0xFF);
   length          = (float)sqrt(v->normal[0] * v->normal[0] + v->normal[1] * v->normal[1]
         + v->normal[2] * v->normal[2]);
   if (length > 0.0f)
   {
      v->normal[0] /= length;
      v->normal[1] /= length;
      v->normal[2] /= length;
   }
   v->tex_coord[0] = (float)(data[3] >> 16) * uv_scale;
   v->tex_coord[1] = (float)(data[3] & 0xFFFF) * uv_scale;
   v->intensity    = (float)((data[0] + 128) & 0xFF) / 255.0f;    /* signed: -0.5 is black, +0.5 white */
}

/******************************************************************************
 Model caches
******************************************************************************/

static unsigned table_slot(const model_cache_t *cache, UINT32 address, unsigned texture_state)
{
   return (((address ^ (texture_state << 9)) * 2654435761u) >> 12) & (cache->table_size - 1);
}

static model_t *find_model(const model_cache_t *cache, UINT32 address, unsigned texture_state)
{
   unsigned slot = table_slot(cache, address, texture_state);

   for (; cache->table[slot]; slot = (slot + 1) & (cache->table_size - 1))
   {
      model_t *model = &cache->models[cache->table[slot] - 1];

      if (model->address == address && model->texture_state == texture_state)
         return model;
   }
   return NULL;
}

/* Forgets all models, and what was to be drawn of them */
static void clear_cache(model_cache_t *cache)
{
   if (cache->num_models)
      memset(cache->table, 0, cache->table_size * sizeof(*cache->table));
   cache->num_models                = 0;
   cache->num_vertices              = 0;
   cache->num_textures              = 0;
   cache->lists[STATE_NORMAL].count = 0;
   cache->lists[STATE_ALPHA].count  = 0;
}

/* Decodes a model into a cache. NULL if that is full: it needs to be cleared
 * then. */
static model_t *cache_model(legacy3d_t *r, model_cache_t *cache, UINT32 address, const UINT32 *h, const UINT32 *end)
{
   vertex_t vertices[4], shared[4];
   model_t *model;
   bool stencil = true;
   unsigned slot, i;

   if (cache->num_models >= cache->max_models)
      return NULL;
   model                      = &cache->models[cache->num_models];
   model->first_texture       = cache->num_textures;
   model->num_textures        = 0;
   r->num_local[STATE_NORMAL] = 0;
   r->num_local[STATE_ALPHA]  = 0;
   memset(shared, 0, sizeof(shared));
   memset(vertices, 0, sizeof(vertices));

   if (!poly_in_bounds(h, end))
      h = NULL;
   for (; h && h[6]; h = next_poly(h, end))
   {
      const int num_vertices = (h[0] & 0x40) ? 4 : 3;
      const float uv_scale   = (h[1] & 0x40) ? 1.0f : 1.0f / 8.0f;
      const bool textured    = (h[6] & 0x400) != 0;
      const UINT32 *data     = h + POLY_HEADER_WORDS;
      float normal[3];
      int j = 0;

      /* Layered polygons are done with the stencil buffer, as are those that
       * likely are shadows: games use translucent polygons without texture or
       * lighting for these, which the hardware stipples. Usually they are also
       * black, with the annoying exception of Spikeout. */
      if (!(h[6] & 0x8) && !((h[6] & 0x00010000) && !(h[6] & 0x00800000) && !textured))
         stencil = false;

      if (textured)
      {
         const int format = (int)((h[6] >> 7) & 7);
         const int width  = 32 << ((h[3] >> 3) & 7);
         const int height = 32 << (h[3] & 7);

         /* The textures of dynamic models are decoded now, those of others
          * whenever they are drawn */
         if (width <= MAX_TEXTURE_SIZE && height <= MAX_TEXTURE_SIZE)
         {
            const UINT32 ref = texture_ref(format, texture_x(r, h), texture_y(r, h), width, height);

            if (cache->dynamic || !add_texture_ref(cache, model, ref))
               decode_texture_ref(r, ref);
         }
      }

      /* Shared vertices come first */
      for (i = 0; i < 4; i++)
      {
         if (h[0] & (1u << i))
            vertices[j++] = shared[i];
      }
      for (; j < num_vertices; j++, data += POLY_VERTEX_WORDS)
         decode_vertex(r, &vertices[j], data, uv_scale);

      /* Sega Rally 2: dust trails often have polygons with seemingly invalid
       * vertices (very large values or 0). Ignoring polygons with both of
       * these bits set fixes that. */
      if ((h[0] & 0x300) == 0x300)
         continue;
      memcpy(shared, vertices, sizeof(shared[0]) * (size_t)num_vertices);

      for (i = 0; i < 3; i++)
         normal[i] = (float)((INT32)h[1 + i] >> 8) * (1.0f / 4194304.0f);
      if (!add_polygon(r, cache, h, vertices, normal))
         return NULL;
   }

   model->address       = address;
   model->texture_state = r->texture_offset.state;
   model->uploads       = r->num_uploads - 1;      /* its textures are yet to be decoded */
   model->stencil       = stencil;
   glBindBuffer(GL_ARRAY_BUFFER, cache->vertices);
   for (i = 0; i < NUM_STATES; i++)
   {
      model->first[i]   = cache->num_vertices;
      model->count[i]   = r->num_local[i];
      if (r->num_local[i])
         glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(cache->num_vertices * sizeof(gl_vertex_t)),
               (GLsizeiptr)(r->num_local[i] * sizeof(gl_vertex_t)), r->local[i]);
      cache->num_vertices += r->num_local[i];
   }

   for (slot = table_slot(cache, address, model->texture_state); cache->table[slot];
         slot = (slot + 1) & (cache->table_size - 1)) { }
   cache->table[slot] = (INT16)++cache->num_models;
   return model;
}

static bool create_cache(model_cache_t *cache, unsigned max_vertices, unsigned max_models, bool dynamic)
{
   const GLenum usage = dynamic ? GL_STREAM_DRAW : GL_STATIC_DRAW;
   const char *name   = dynamic ? "dynamic" : "static";

   cache->dynamic = dynamic;
   while (glGetError() != GL_NO_ERROR) { }
   glGenBuffers(1, &cache->vertices);
   glBindBuffer(GL_ARRAY_BUFFER, cache->vertices);
   for (;;)
   {
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(max_vertices * sizeof(gl_vertex_t)), NULL, usage);
      if (glGetError() == GL_NO_ERROR)
         break;
      /* Is there room for a smaller one? */
      if (max_vertices <= NUM_LOCAL_VERTICES)
      {
         ErrorLog("OpenGL was unable to provide a %s vertex buffer.", name);
         return false;
      }
      max_vertices = max_vertices >= 2 * NUM_LOCAL_VERTICES ? max_vertices - NUM_LOCAL_VERTICES : NUM_LOCAL_VERTICES;
   }
   InfoLog("Legacy3D: %s vertex buffer of %1.2f MB", name, (double)(max_vertices * sizeof(gl_vertex_t)) / 1048576.0);

   cache->max_vertices = max_vertices;
   cache->max_models   = max_models;
   for (cache->table_size = 1024; cache->table_size < 2 * max_models; cache->table_size *= 2) { }
   cache->models       = (model_t *)malloc(max_models * sizeof(*cache->models));
   cache->table        = (INT16 *)calloc(cache->table_size, sizeof(*cache->table));
   if (!cache->models || !cache->table)
   {
      ErrorLog("Insufficient memory for model cache.");
      return false;
   }
   return true;
}

static void free_cache(model_cache_t *cache)
{
   glDeleteBuffers(1, &cache->vertices);
   free(cache->models);
   free(cache->table);
   free(cache->textures);
   free(cache->lists[STATE_NORMAL].instances);
   free(cache->lists[STATE_ALPHA].instances);
}

/******************************************************************************
 Drawing

 Instances of models are listed by the cache that has them, for one vertex
 buffer to be bound for a whole list. This may cause priority problems among
 alpha polygons.
******************************************************************************/

static void draw_list(const legacy3d_t *r, const model_cache_t *cache, enum poly_state state)
{
   const draw_list_t *list = &cache->lists[state];
   const GLint *loc        = r->uniforms;
   unsigned viewport       = ~0u;
   GLenum front_face       = GL_CW;
   bool cull = true, stencil = false;
   unsigned i;

   if (!list->count)
      return;

   glBindBuffer(GL_ARRAY_BUFFER, cache->vertices);
   for (i = 0; i < NUM_ATTRIBUTES; i++)
   {
      if (r->attributes[i] != -1)
         glVertexAttribPointer((GLuint)r->attributes[i], attributes[i].size, GL_FLOAT, GL_FALSE, sizeof(gl_vertex_t),
               (const GLvoid *)attributes[i].offset);
   }
   if (state == STATE_ALPHA)
   {
      glEnable(GL_BLEND);
      glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
   }
   else
      glDisable(GL_BLEND);
   glFrontFace(GL_CW);

   for (i = 0; i < list->count; i++)
   {
      const instance_t *instance = &list->instances[i];

      if (instance->viewport != viewport)
      {
         const viewport_t *vp = &r->viewports[instance->viewport];

         viewport = instance->viewport;
         glUniform3fv(loc[U_LIGHTING], 2, vp->lighting);
         glUniformMatrix4fv(loc[U_PROJECTION], 1, GL_FALSE, vp->projection);
         glUniform1f(loc[U_FOG_DENSITY], vp->fog_density);
         glUniform1f(loc[U_FOG_START], vp->fog_start);
         glUniform3fv(loc[U_FOG_COLOUR], 1, vp->fog_colour);
         glUniform4fv(loc[U_SPOT_ELLIPSE], 1, vp->spot_ellipse);
         glUniform2fv(loc[U_SPOT_RANGE], 1, vp->spot_range);
         glUniform3fv(loc[U_SPOT_COLOUR], 1, vp->spot_colour);
         glViewport(vp->rect.x, vp->rect.y, vp->rect.width, vp->rect.height);
      }
      if (instance->stencil != stencil)
      {
         stencil = instance->stencil;
         if (stencil)
            glEnable(GL_STENCIL_TEST);
         else
            glDisable(GL_STENCIL_TEST);
      }
      if ((instance->front_face != 0) != cull)
      {
         cull = !cull;
         if (cull)
            glEnable(GL_CULL_FACE);
         else
            glDisable(GL_CULL_FACE);
      }
      if (cull && instance->front_face != front_face)
      {
         front_face = instance->front_face;
         glFrontFace(front_face);
      }
      glUniformMatrix4fv(loc[U_MODEL_VIEW], 1, GL_FALSE, instance->matrix);
      glDrawArrays(GL_TRIANGLES, (GLint)instance->first, (GLsizei)instance->count);
   }

   if (stencil)
      glDisable(GL_STENCIL_TEST);
   if (!cull)
      glEnable(GL_CULL_FACE);
}

static void draw_lists(const legacy3d_t *r)
{
   draw_list(r, &r->vrom_cache, STATE_NORMAL);
   draw_list(r, &r->poly_cache, STATE_NORMAL);
   draw_list(r, &r->vrom_cache, STATE_ALPHA);
   draw_list(r, &r->poly_cache, STATE_ALPHA);
}

/*
 * Whether the current matrix reverses the winding of polygons, but not their
 * normals:
 *
 * The Real3D culls back faces in view space by the normal of the polygon,
 * unlike OpenGL, which goes by its edges on the screen. So a matrix may mirror
 * an axis without rotating the normal, which flips the winding and makes the
 * polygon invisible in OpenGL but not on the Real3D.
 *
 * To detect this take a polygon with edges X = [1 0 0] and Y = [0 1 0] and
 * normal Z = [0 0 1]. The cross product P of the transformed edges is what
 * OpenGL would use for culling. Z is transformed by the normal matrix,
 * Transpose(Inverse(M)). If the Z components of the two have opposite signs
 * the winding mode must be switched. The latter is the former divided by the
 * determinant of the matrix, so the sign of that decides. Without any Z
 * component there is no telling, and nothing is culled.
 *
 * Z has to be adjusted by the sign of the Z axis of the coordinate system
 * matrix, see add_polygon().
 */
static GLenum matrix_front_face(const legacy3d_t *r)
{
   const float *m  = r->matrix;
   const float p   = m[0] * m[5] - m[1] * m[4];
   const float det = m[0] * (m[10] * m[5] - m[6] * m[9]) - m[1] * (m[10] * m[4] - m[6] * m[8])
      + m[2] * (m[9] * m[4] - m[5] * m[8]);

   if (p == 0.0f || !(r->z_sign * det != 0.0f))
      return 0;
   return r->z_sign * det < 0.0f ? GL_CCW : GL_CW;
}

/* Adds a model to the lists */
static void draw_model(legacy3d_t *r, UINT32 address)
{
   const unsigned texture_state = r->texture_offset.state;
   model_cache_t *cache         = address < POLY_RAM_WORDS ? &r->poly_cache : &r->vrom_cache;
   model_t *model;
   GLenum front_face;
   int i;

   if (address == 0x200000)      /* Virtual On 2 (during boot-up, causes slow-down) */
      return;

   model = find_model(cache, address, texture_state);
   if (!model && cache == &r->vrom_cache && (model = find_model(&r->poly_cache, address, texture_state)))
      cache = &r->poly_cache;
   if (!model)
   {
      const UINT32 *data = address < POLY_RAM_WORDS ? &r->poly_ram[address] : &r->vrom[address];
      const UINT32 *end  = address < POLY_RAM_WORDS ? r->poly_ram + POLY_RAM_WORDS : r->vrom + VROM_WORDS;

      if (cache == &r->vrom_cache && poly_in_bounds(data, end))
      {
         const UINT32 *h;

         /* It is dynamic if it takes colours from polygon RAM */
         for (h = data; h; h = h[6] ? next_poly(h, end) : NULL)
         {
            if (!(h[1] & 2))
            {
               cache = &r->poly_cache;
               break;
            }
         }
      }
      model = cache_model(r, cache, address, data, end);
      if (!model)
      {
         /* Draws what there is and tries again. This throws away the static
          * models too, so those have to be decoded again. */
         draw_lists(r);
         clear_cache(&r->vrom_cache);
         clear_cache(&r->poly_cache);
         model = cache_model(r, cache, address, data, end);
      }
      if (!model)
      {
         if (!r->model_error)
            ErrorLog("Encountered a model that was too large to cache (at %08X)!", address);
         r->model_error = true;
         return;
      }
   }

   /* If there is a sheet for each format its textures stay until they change */
   if (!cache->dynamic && (model->uploads != r->num_uploads || r->num_sheets < NUM_FORMATS))
   {
      unsigned j;

      for (j = 0; j < model->num_textures; j++)
         decode_texture_ref(r, cache->textures[model->first_texture + j]);
      model->uploads = r->num_uploads;
   }

   front_face = matrix_front_face(r);
   for (i = 0; i < NUM_STATES; i++)
   {
      draw_list_t *list = &cache->lists[i];
      instance_t *instance;

      if (!model->count[i]
            || !reserve((void **)&list->instances, &list->capacity, list->count + 1, sizeof(*list->instances)))
         continue;
      instance             = &list->instances[list->count++];
      mat4_copy(instance->matrix, r->matrix);
      instance->first      = model->first[i];
      instance->count      = model->count[i];
      instance->viewport   = r->num_viewports - 1;
      instance->front_face = front_face;
      instance->stencil    = model->stencil;
   }
}

/******************************************************************************
 The scene
******************************************************************************/

/* Column-major (OpenGL) index of a row and column */
#define CM(row, column) ((column) * 4 + (row))

/* Multiplies the modelview matrix by one of the Real3D's, a 12-bit number
 * relative to the base */
static void mult_matrix(legacy3d_t *r, UINT32 number)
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

/* Starts the modelview matrix of a viewport. The Real3D has vectors in Z, X, Y
 * order and Y and Z opposite of OpenGL's: see New3D.c, init_matrix(). */
static void init_matrix(legacy3d_t *r, UINT32 base_address)
{
   static const float order[16] = {
      0.0f,  0.0f, -1.0f, 0.0f,
      1.0f,  0.0f,  0.0f, 0.0f,
      0.0f, -1.0f,  0.0f, 0.0f,
      0.0f,  0.0f,  0.0f, 1.0f
   };

   mat4_copy(r->matrix, order);
   if (r->step == 0x10)
   {
      /* Seems to help with the extremely large coordinates of Step 1.0 */
      int i;

      for (i = 0; i < 12; i++)
         r->matrix[i] *= 1.0f / 2048.0f;
   }
   r->matrix_base = (const float *)culling_address(r, base_address);
   r->z_sign      = r->matrix_base ? -r->matrix_base[5] : 1.0f;
   mult_matrix(r, 0);         /* the coordinate system */
}

static void descend_nodes(legacy3d_t *r, UINT32 address);

/* A list of pointers to culling nodes, which is drawn from its end */
static void descend_list(legacy3d_t *r, UINT32 address)
{
   const UINT32 *list = culling_address(r, address);
   const int size     = (int)((address >= 0x800000 ? 0x800000 + CULLING_RAM_HI_WORDS : CULLING_RAM_LO_WORDS) - address);
   int last;

   if (!list || r->list_depth >= MAX_LIST_DEPTH)
      return;
   r->list_depth++;
   for (last = 0; last < size && !(list[last] & 0x02000000); last++)
   {
      /* Not the end, but not an element either */
      if (list[last] == 0 || (list[last] >> 24) != 0)
         break;
   }
   if (last == size || !(list[last] & 0x02000000))
      last--;

   for (; last >= 0; last--)
   {
      const UINT32 node = list[last] & 0x00FFFFFF;

      if (!(list[last] & 0x01000000)         /* Fighting Vipers */
            && node != 0 && node != 0x800800)
         descend_nodes(r, node);
   }
   r->list_depth--;
}

/* Follows a pointer whose type is in its upper 8 bits */
static void descend_pointer(legacy3d_t *r, UINT32 pointer)
{
   const UINT32 address = pointer & 0x00FFFFFF;

   if (!address)
      return;
   switch (pointer >> 24)
   {
      case 0x00:
         descend_nodes(r, address);
         break;
      case 0x01:     /* perhaps bit 1 is a flag in this case? */
      case 0x03:
         draw_model(r, address);
         break;
      case 0x04:
         descend_list(r, address);
         break;
      default:
         break;
   }
}

/* Words 3 and higher of a culling node, by their numbers on step 1.5+ */
#define NODE_WORD(n) node[(n) - r->node_offset]

/* Draws a culling node and then its siblings, which keep its texture offset */
static void descend_nodes(legacy3d_t *r, UINT32 address)
{
   const texture_offset_t saved_offset = r->texture_offset;
   const int saved_depth               = r->node_depth;

   for (;;)
   {
      const UINT32 *node = culling_address(r, address);
      const UINT32 *lods;
      float saved_matrix[16];
      UINT32 child, sibling;
#ifdef DEBUG
      const bool saved_highlight = r->highlight;
#endif

      if (++r->node_depth >= MAX_NODE_DEPTH || !node)
         break;
      child   = NODE_WORD(7);
      sibling = NODE_WORD(8);

      if (node[0] & 0x04)
         r->colour_table = ((NODE_WORD(3) >> 19) | ((child >> 28) << 13) | ((sibling >> 25) << 17))
            & (POLY_RAM_WORDS - 1);
      if (!r->node_offset && (node[2] & 0x8000))      /* step 1.5+ */
      {
         r->texture_offset.x     = (int)(32 * ((node[2] >> 7) & 0x7F));
         r->texture_offset.y     = (int)(32 * (node[2] & 0x7F));
         r->texture_offset.bank  = (int)((node[2] & 0x4000) >> 4);
         r->texture_offset.state = node[2] & 0x7FFF;
      }
#ifdef DEBUG
      r->highlight = r->config.highlight_node_word >= 0
         && (node[r->config.highlight_node_word] & r->config.highlight_node_mask) != 0;
#endif

      mat4_copy(saved_matrix, r->matrix);
      if (node[0] & 0x10)
         mat4_translate(r->matrix, float_of(NODE_WORD(4)), float_of(NODE_WORD(5)), float_of(NODE_WORD(6)));
      else if (NODE_WORD(3) & 0xFFF)
         mult_matrix(r, NODE_WORD(3) & 0xFFF);

      if (!(node[0] & 0x08))
         descend_pointer(r, child);
      else if ((lods = culling_address(r, child)) != NULL)     /* a table of four, for levels of detail */
      {
         if (NODE_WORD(3) & 0x20000000)
            descend_nodes(r, lods[0] & 0x00FFFFFF);
         else
            draw_model(r, lods[0] & 0x00FFFFFF);
      }

      mat4_copy(r->matrix, saved_matrix);
#ifdef DEBUG
      r->highlight = saved_highlight;
#endif

      /* This seems to say that the sibling is not valid (or there would be
       * circular references) */
      if ((node[0] & 0x07) == 0x06)
         break;
      if ((sibling >> 24) != 0 || !(sibling & 0x00FFFFFF))
      {
         descend_pointer(r, sibling);
         break;
      }
      address = sibling;
   }
   r->texture_offset = saved_offset;
   r->node_depth     = saved_depth;
}

/* Reads the parameters of a viewport */
static void setup_viewport(const legacy3d_t *r, viewport_t *vp, const UINT32 *words)
{
   const int x         = (int)((words[0x1A] & 0xFFFF) >> 4);     /* 12.4 fixed point */
   const int y         = (int)(words[0x1A] >> 20);
   const int width     = (int)((words[0x14] & 0xFFFF) >> 2);     /* 14.2 */
   const int height    = (int)(words[0x14] >> 18);
   /* The upper and lower half-angles of the field of view, in radians */
   const float fov_y   = ((float)asin(float_of(words[0x0E])) + (float)asin(float_of(words[0x12])))
      * (float)(180.0 / 3.14159265358979323846);
   const float start   = 1.0f / float_of(words[0x21]);
   const UINT32 colour = words[0x20] >> 11;                      /* RGB1 */

   vp->rect.y      = (int)r->y_offset + (int)((float)(384 - (y + height)) * r->y_ratio);
   vp->rect.height = (int)((float)height * r->y_ratio);
   if (r->config.wide_screen && x == 0 && width >= 495 && y == 0 && height >= 383)
   {
      /* One that covers the screen has its whole width. The field of view only
       * grows in X. */
      vp->rect.x     = 0;
      vp->rect.width = (int)r->total_x_res;
      mat4_perspective(vp->projection, fov_y, (float)vp->rect.width / (float)vp->rect.height, 0.1f, 1e5f);
   }
   else
   {
      vp->rect.x     = (int)r->x_offset + (int)((float)x * r->x_ratio);
      vp->rect.width = (int)((float)width * r->x_ratio);
      mat4_perspective(vp->projection, fov_y, (float)width / (float)height, 0.1f, 1e5f);
   }

   /* The sun vector points toward the sun */
   vp->lighting[0] = float_of(words[0x05]);
   vp->lighting[1] = float_of(words[0x06]);
   vp->lighting[2] = float_of(words[0x04]);
   vp->lighting[3] = float_of(words[0x07]);                                      /* sun intensity */
   vp->lighting[4] = (float)((words[0x24] >> 8) & 0xFF) * (float)(1.0 / 255.0);  /* ambient intensity */
   vp->lighting[5] = 0.0f;

   /* Spotlight. Its size, which may have a fractional part below bit 16,
    * appears to be in terms of the physical resolution (unconfirmed). */
   vp->spot_ellipse[0] = (float)((words[0x1E] >> 3) & 0x1FFF) * r->x_ratio + (float)r->x_offset;
   vp->spot_ellipse[1] = (384.0f - (float)((words[0x1D] >> 3) & 0x1FFF)) * r->y_ratio + (float)r->y_offset;
   vp->spot_ellipse[2] = 496.0f / (float)sqrt((float)(words[0x1E] >> 16)) * r->x_ratio;
   vp->spot_ellipse[3] = 384.0f / (float)sqrt((float)(words[0x1D] >> 16)) * r->y_ratio;
   vp->spot_range[0]   = start;
   vp->spot_range[1]   = float_of(words[0x1F]) + start;
   vp->spot_colour[0]  = (colour & 4) ? 1.0f : 0.0f;
   vp->spot_colour[1]  = (colour & 2) ? 1.0f : 0.0f;
   vp->spot_colour[2]  = (colour & 1) ? 1.0f : 0.0f;

   vp->fog_colour[0]   = (float)((words[0x22] >> 16) & 0xFF) * (float)(1.0 / 255.0);
   vp->fog_colour[1]   = (float)((words[0x22] >> 8) & 0xFF) * (float)(1.0 / 255.0);
   vp->fog_colour[2]   = (float)(words[0x22] & 0xFF) * (float)(1.0 / 255.0);
   vp->fog_density     = float_of(words[0x23]);
   vp->fog_start       = (float)(INT16)(words[0x25] & 0xFFFF) * (float)(1.0 / 255.0);
   if (!is_finite(words[0x23]))        /* Star Wars Trilogy */
      vp->fog_density  = vp->fog_start = 0.0f;
}

/* Whether a vector element that usually is 1 or -1 is */
static bool is_unit(float value)
{
   return !(value * value > 1.05f) && !(value * value < 0.95f);
}

static void draw_viewport(legacy3d_t *r, const UINT32 *words)
{
   static const texture_offset_t no_offset = { 0, 0, 0, 0 };

   init_matrix(r, words[0x16] & 0xFFFFFF);
   /* Weird coordinate systems usually indicate scenes that will choke the
    * renderer */
   if (r->matrix_base && !(is_unit(r->matrix_base[5]) && is_unit(r->matrix_base[6]) && is_unit(r->matrix_base[10])))
      return;
   if (!reserve((void **)&r->viewports, &r->max_viewports, r->num_viewports + 1, sizeof(*r->viewports)))
      return;
   setup_viewport(r, &r->viewports[r->num_viewports++], words);

   r->texture_offset = no_offset;
   r->node_depth     = 0;
   r->list_depth     = 0;
   descend_pointer(r, words[2]);
}

/******************************************************************************
 A frame
******************************************************************************/

static void legacy3d_render_frame(void *object)
{
   legacy3d_t *r = (legacy3d_t *)object;
   unsigned num_viewports = 0;
   UINT32 address = 0x800000;
   int priority;
   unsigned i;

   r->vertex_error = false;
   r->model_error  = false;
   if (r->target)
      glBindFramebuffer(GL_FRAMEBUFFER, r->target);

   /* Block culling turns the 3D off */
   if (r->block_culling && !r->config.no_white_flash)
   {
      glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT);
      if (r->target)
         glBindFramebuffer(GL_FRAMEBUFFER, 0);
      return;
   }

   /* All of the state is set every frame, as the frontend draws in the same
    * context in between */
   glDepthFunc(GL_LESS);
   glDepthMask(GL_TRUE);
   glEnable(GL_DEPTH_TEST);
   glClearDepth(1.0);
   glFrontFace(GL_CW);
   glCullFace(GL_BACK);
   glEnable(GL_CULL_FACE);
   glStencilFunc(GL_EQUAL, 0, 0xFF);
   glStencilOp(GL_KEEP, GL_INCR, GL_INCR);
   glStencilMask(0xFF);
   glDisable(GL_STENCIL_TEST);

   glUseProgram(r->program);
   for (i = 0; i < r->num_maps; i++)
   {
      glActiveTexture((GLenum)(GL_TEXTURE0 + i));
      glBindTexture(GL_TEXTURE_2D, r->maps[i]);
   }
   for (i = 0; i < NUM_ATTRIBUTES; i++)
   {
      if (r->attributes[i] != -1)
         glEnableVertexAttribArray((GLuint)r->attributes[i]);
   }

   /* The viewports. They are drawn from the last one to the first. */
   while (num_viewports < MAX_VIEWPORTS)
   {
      const UINT32 *words = culling_address(r, address);

      if (!words || words[1] == 0)     /* the memory probably has not been set up yet */
         break;
      r->viewport_addresses[num_viewports++] = address;
      if (words[1] == 0x01000000)
         break;
      address = words[1];
   }

#ifdef DEBUG
   if (r->config.flush_models)
      clear_cache(&r->vrom_cache);
#endif
   clear_cache(&r->poly_cache);
   for (priority = 0; priority < 4; priority++)
   {
      r->num_viewports                       = 0;
      r->vrom_cache.lists[STATE_NORMAL].count = r->vrom_cache.lists[STATE_ALPHA].count = 0;
      r->poly_cache.lists[STATE_NORMAL].count = r->poly_cache.lists[STATE_ALPHA].count = 0;
      glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      for (i = num_viewports; i > 0; i--)
      {
         const UINT32 *words = culling_address(r, r->viewport_addresses[i - 1]);

         if ((int)((words[0] >> 3) & 3) == priority)
            draw_viewport(r, words);
      }
      draw_lists(r);
   }

   for (i = 0; i < NUM_ATTRIBUTES; i++)
   {
      if (r->attributes[i] != -1)
         glDisableVertexAttribArray((GLuint)r->attributes[i]);
   }
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   glFrontFace(GL_CW);
   glDisable(GL_CULL_FACE);
   glDisable(GL_BLEND);
   glUseProgram(0);
   glActiveTexture(GL_TEXTURE0);
   if (r->target)
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

/******************************************************************************
 Set-up
******************************************************************************/

static bool load_program(legacy3d_t *r, const legacy3d_config_t *config)
{
   const char *const *vertex   = vertex_shader;
   const char *const *fragment = config->multi_texture ? fragment_shader_multi : fragment_shader;
   unsigned vertex_count       = COUNT(vertex_shader);
   unsigned fragment_count     = config->multi_texture ? COUNT(fragment_shader_multi) : COUNT(fragment_shader);
   const char *vertex_text, *fragment_text;
   void *vertex_file   = NULL, *fragment_file = NULL;
   GLint linked        = GL_FALSE;
   bool ok             = true;
   int64_t length;
   unsigned i;

   /* The user may have others */
   if (config->vertex_shader && *config->vertex_shader)
   {
      ok            = filestream_read_file(config->vertex_shader, &vertex_file, &length) != 0;
      vertex_text   = (const char *)vertex_file;
      vertex        = &vertex_text;
      vertex_count  = 1;
      if (!ok)
         ErrorLog("Unable to open shader source file: %s", config->vertex_shader);
   }
   if (config->fragment_shader && *config->fragment_shader && ok)
   {
      ok             = filestream_read_file(config->fragment_shader, &fragment_file, &length) != 0;
      fragment_text  = (const char *)fragment_file;
      fragment       = &fragment_text;
      fragment_count = 1;
      if (!ok)
         ErrorLog("Unable to open shader source file: %s", config->fragment_shader);
   }
   if (ok)
      r->program = gl_program_load(vertex, vertex_count, fragment, fragment_count);
   free(vertex_file);
   free(fragment_file);
   if (!ok)
      return false;

   glGetProgramiv(r->program, GL_LINK_STATUS, &linked);
   if (!linked)
   {
      ErrorLog("Legacy3D: the shaders do not work with this OpenGL driver.");
      return false;
   }
   for (i = 0; i < NUM_UNIFORMS; i++)
      r->uniforms[i]   = glGetUniformLocation(r->program, uniform_names[i]);
   for (i = 0; i < NUM_ATTRIBUTES; i++)
      r->attributes[i] = glGetAttribLocation(r->program, attributes[i].name);
   return true;
}

/* Binds the samplers of the program to texture units, and tells how many it
 * has */
static unsigned bind_samplers(const legacy3d_t *r, unsigned max_maps)
{
   static const char *const names[] = { "textureMap", "textureMap0", "textureMap1", "textureMap2", "textureMap3",
      "textureMap4", "textureMap5", "textureMap6", "textureMap7" };
   unsigned i, count = 0;

   glUseProgram(r->program);
   for (i = 0; i < COUNT(names) && count < max_maps; i++)
   {
      const GLint loc = glGetUniformLocation(r->program, names[i]);

      if (loc != -1)
         glUniform1i(loc, (GLint)count++);
   }
   return count;
}

/* Creates the texture maps: as many as the program can use, with as few of
 * the sheets in each as it takes. A sheet is for one format, unless there is
 * not enough video memory. */
static bool create_maps(legacy3d_t *r, const legacy3d_config_t *config)
{
   GLint units = 0, max_size = 0;
   unsigned max_maps, num_samplers, i;
   int extent;      /* sheets along the side of a map */

   glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
   glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
   max_maps = config->max_texture_maps > 0 ? (unsigned)config->max_texture_maps : 1;
   if (max_maps > LEGACY3D_MAX_TEXTURE_MAPS)
      max_maps = LEGACY3D_MAX_TEXTURE_MAPS;
   if (units > 0 && max_maps > (unsigned)units)
      max_maps = (unsigned)units;
   num_samplers = bind_samplers(r, max_maps);
   if (!num_samplers)
   {
      ErrorLog("Fragment shader must contain at least one 'textureMap' uniform.");
      return false;
   }

   extent = max_size / SHEET_SIZE;
   if (extent > config->max_texture_map_extent)
      extent = config->max_texture_map_extent;
   if (extent < 1)
      extent = 1;
   while (extent > 1 && (int)num_samplers * (extent - 1) * (extent - 1) >= NUM_FORMATS)
      extent--;

   for (;; extent--)
   {
      const unsigned per_map = (unsigned)(extent * extent);
      const int size         = extent * SHEET_SIZE;
      unsigned created       = 0;

      r->num_maps = 1 + (NUM_FORMATS - 1) / per_map;
      if (r->num_maps > num_samplers)
         r->num_maps = num_samplers;
      while (glGetError() != GL_NO_ERROR) { }
      glGenTextures((GLsizei)r->num_maps, r->maps);
      for (i = 0; i < r->num_maps; i++)
      {
         glActiveTexture((GLenum)(GL_TEXTURE0 + i));
         glBindTexture(GL_TEXTURE_2D, r->maps[i]);
         /* The fragment shader does its own interpolation */
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
         glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
         glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
         if (glGetError() != GL_NO_ERROR)
            break;      /* out of video memory, or the size is too large */
         created++;
      }
      if (created == r->num_maps || (extent == 1 && created))
      {
         glDeleteTextures((GLsizei)(r->num_maps - created), r->maps + created);
         r->num_maps   = created;
         r->num_sheets = created * per_map;
         if (r->num_sheets > NUM_FORMATS)
            r->num_sheets = NUM_FORMATS;
         break;
      }
      glDeleteTextures((GLsizei)r->num_maps, r->maps);
      r->num_maps = 0;
      if (extent == 1)
      {
         ErrorLog("OpenGL was unable to provide any 2048x2048-texel texture maps.");
         return false;
      }
   }
   glUniform1f(r->uniforms[U_MAP_SIZE], (float)(extent * SHEET_SIZE));
   InfoLog("Legacy3D: %u texture format(s) in %u texture map(s) of %dx%d texels", r->num_sheets, r->num_maps,
         extent * SHEET_SIZE, extent * SHEET_SIZE);

   if (!(r->sheets = (sheet_t *)calloc(r->num_sheets, sizeof(*r->sheets))))
      return false;
   for (i = 0; i < r->num_sheets; i++)
   {
      const unsigned position = i % (unsigned)(extent * extent);

      r->sheets[i].map = i / (unsigned)(extent * extent);
      r->sheets[i].x   = (int)(position % (unsigned)extent) * SHEET_SIZE;
      r->sheets[i].y   = (int)(position / (unsigned)extent) * SHEET_SIZE;
   }
   for (i = 0; i < NUM_FORMATS; i++)
      r->format_sheets[i] = &r->sheets[i % r->num_sheets];
   return true;
}

/******************************************************************************
 Interface
******************************************************************************/

static void legacy3d_attach_memory(void *object, const UINT32 *culling_ram_lo, const UINT32 *culling_ram_hi,
      const UINT32 *poly_ram, const UINT32 *vrom, const UINT16 *texture_ram)
{
   legacy3d_t *r = (legacy3d_t *)object;

   r->culling_ram_lo = culling_ram_lo;
   r->culling_ram_hi = culling_ram_hi;
   r->poly_ram       = poly_ram;
   r->vrom           = vrom;
   r->texture_ram    = texture_ram;
}

static void legacy3d_set_stepping(void *object, int stepping)
{
   legacy3d_t *r = (legacy3d_t *)object;

   r->step = stepping;
   if (stepping == 0x15 || stepping == 0x20 || stepping == 0x21)
   {
      r->node_offset   = 0;                  /* culling nodes are 10 words */
      r->vertex_factor = 1.0f / 2048.0f;     /* vertices are in 13.11 format */
   }
   else
   {
      r->step          = 0x10;
      r->node_offset   = 2;                  /* 8 words */
      r->vertex_factor = 1.0f / 128.0f;      /* 17.7 */
   }
}

static void legacy3d_set_sun_clamp(void *object, bool enable)
{
   (void)object;
   (void)enable;
}

static void legacy3d_set_block_culling(void *object, bool enable)
{
   ((legacy3d_t *)object)->block_culling = enable;
}

static float legacy3d_los_value(void *object, int layer)
{
   (void)object;
   (void)layer;
   return 0.0f;
}

static bool legacy3d_configure(void *object, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned target)
{
   legacy3d_t *r = (legacy3d_t *)object;

   (void)total_y_res;
   r->x_ratio     = (float)x_res / 496.0f;
   r->y_ratio     = (float)y_res / 384.0f;
   r->x_offset    = x_offset;
   r->y_offset    = y_offset;
   r->total_x_res = total_x_res;
   r->target      = target;
   return r->ready;
}

static void legacy3d_set_render_target(void *object, unsigned target)
{
   ((legacy3d_t *)object)->target = target;
}

static void legacy3d_free(void *object)
{
   legacy3d_t *r = (legacy3d_t *)object;

   glUseProgram(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   glDeleteProgram(r->program);
   glDeleteTextures((GLsizei)r->num_maps, r->maps);
   free_cache(&r->vrom_cache);
   free_cache(&r->poly_cache);
   free(r->viewports);
   free(r->local[STATE_NORMAL]);
   free(r->local[STATE_ALPHA]);
   free(r->texels);
   free(r->sheets);
   free(r);
}

bool legacy3d_create(render3d_t *render, const legacy3d_config_t *config)
{
   legacy3d_t *r = (legacy3d_t *)calloc(1, sizeof(*r));

   if (!r)
      return false;
   r->config                 = *config;
   r->config.vertex_shader   = NULL;      /* these need not stay */
   r->config.fragment_shader = NULL;
   r->colour_table           = 0x400;
   legacy3d_set_stepping(r, 0x10);
   init_byte_formats(r);

   r->texels              = (UINT8 *)malloc(MAX_TEXTURE_SIZE * MAX_TEXTURE_SIZE * 4);
   r->local[STATE_NORMAL] = (gl_vertex_t *)malloc(NUM_LOCAL_VERTICES * sizeof(gl_vertex_t));
   r->local[STATE_ALPHA]  = (gl_vertex_t *)malloc(NUM_LOCAL_VERTICES * sizeof(gl_vertex_t));
   r->ready               = r->texels && r->local[STATE_NORMAL] && r->local[STATE_ALPHA]
      && create_cache(&r->vrom_cache, NUM_STATIC_VERTICES, NUM_STATIC_MODELS, false)
      && create_cache(&r->poly_cache, NUM_DYNAMIC_VERTICES, NUM_DYNAMIC_MODELS, true)
      && load_program(r, config)
      && create_maps(r, config);

   render->real3d.object            = r;
   render->real3d.attach_memory     = legacy3d_attach_memory;
   render->real3d.set_stepping      = legacy3d_set_stepping;
   render->real3d.upload_textures   = legacy3d_upload_textures;
   render->real3d.set_sun_clamp     = legacy3d_set_sun_clamp;
   render->real3d.set_block_culling = legacy3d_set_block_culling;
   render->real3d.los_value         = legacy3d_los_value;
   render->real3d.render_frame      = legacy3d_render_frame;
   render->configure                = legacy3d_configure;
   render->set_render_target        = legacy3d_set_render_target;
   render->free                     = legacy3d_free;
   return true;
}
