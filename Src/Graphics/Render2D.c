/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2012 Bart Trzynadlowski, Nik Henson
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
 * Render2D.c
 *
 * The tile generator's graphics on the screen, and the pass that brings a
 * supersampled or colour-corrected frame there.
 *
 * To-Do List
 * ----------
 * - Is there a universal solution to the 'ROLLING START' scrolling bug (Scud
 *   Race) and the scrolling text during Magical Truck Adventure's attract
 *   mode? To fix Scud Race, either the stencil mask or the h-scroll value must
 *   be shifted by 16 pixels. Magical Truck Adventure is similar but opposite.
 *   Perhaps this is a function of timing registers accessed via JTAG?
 * - Is there a better way to handle the overscan regions in wide screen mode?
 *   Is clearing two thin viewports better than one big clear?
 * - Are v-scroll values 9 or 10 bits? (Does it matter?) Lost World seems to
 *   have some scrolling issues.
 *
 * Tile Generator Hardware Overview
 * --------------------------------
 *
 * Model 3's medium resolution tile generator hardware appears to be derived
 * from the Model 2 and System 24 chipset, but is much simpler. It consists of
 * four 64x64 tile layers, comprised of 8x8 pixel tiles, with configurable
 * priorities. There may be additional features but so far, no known Model 3
 * games use them.
 *
 * VRAM is comprised of 1 MB for tile data and an additional 128 KB for the
 * palette (each color occupies 32 bits). The four tilemap layers are referred
 * to as: A (0), A' (1), B (2), and B' (3). Palette RAM may be located on a
 * separate RAM IC.
 *
 * Registers
 * ---------

	 0xF1180020:         -------- -------- -------- -------- ?
						 -------- -------- x------- -------- Layer 3 bitdepth (0 = 8-bit, 1 = 4-bit)
						 -------- -------- -x------ -------- Layer 2 bitdepth (0 = 8-bit, 1 = 4-bit)
						 -------- -------- --x----- -------- Layer 1 bitdepth (0 = 8-bit, 1 = 4-bit)
						 -------- -------- ---x---- -------- Layer 0 bitdepth (0 = 8-bit, 1 = 4-bit)
						 -------- -------- ----x--- -------- Layer 3 priority (0 = below 3D, 1 = above 3D)
						 -------- -------- -----x-- -------- Layer 2 priority (0 = below 3D, 1 = above 3D)
						 -------- -------- ------x- -------- Layer 1 priority (0 = below 3D, 1 = above 3D)
						 -------- -------- -------x -------- Layer 0 priority (0 = below 3D, 1 = above 3D)

	 0xF1180040:                                             Layer 0 & 1 modulation
						 -------- xxxxxxxx -------- -------- Red component
						 -------- -------- xxxxxxxx -------- Green component
						 -------- -------- -------- xxxxxxxx Blue component

	 0xF1180044:                                             Layer 2 & 3 modulation
						 -------- xxxxxxxx -------- -------- Red component
						 -------- -------- xxxxxxxx -------- Green component
						 -------- -------- -------- xxxxxxxx Blue component

	 0xF1180060:         x------- -------- -------- -------- Layer 0 enable
						 -------x xxxxxxxx -------- -------- Layer 0 Y scroll position
						 -------- -------- x------- -------- Layer 0 X line scroll enable
						 -------- -------- -------x xxxxxxxx Layer 0 X scroll position

	 0xF1180064:         x------- -------- -------- -------- Layer 1 enable
						 -------x xxxxxxxx -------- -------- Layer 1 Y scroll position
						 -------- -------- x------- -------- Layer 1 X line scroll enable
						 -------- -------- -------x xxxxxxxx Layer 1 X scroll position

	 0xF1180068:         x------- -------- -------- -------- Layer 2 enable
						 -------x xxxxxxxx -------- -------- Layer 2 Y scroll position
						 -------- -------- x------- -------- Layer 2 X line scroll enable
						 -------- -------- -------x xxxxxxxx Layer 2 X scroll position

	 0xF118006C:         x------- -------- -------- -------- Layer 3 enable
						 -------x xxxxxxxx -------- -------- Layer 3 Y scroll position
						 -------- -------- x------- -------- Layer 3 X line scroll enable
						 -------- -------- -------x xxxxxxxx Layer 3 X scroll position

 *
 * VRAM Memory Map
 * ---------------
 *
 * The lower 1 MB of VRAM is used for storing tiles, per-line horizontal scroll
 * values, and the stencil mask, which determines which of each pair of layers
 * is displayed on a given line and column.
 *
 *    00000-F5FFF   Tile pattern data
 *    F6000-F63FF   Layer A horizontal scroll table (512 lines)
 *    F6400-F67FF   Layer A' horizontal scroll table
 *    F6800-F6BFF   Layer B horizontal scroll table
 *    F6C00-F6FFF   Layer B' horizontal scroll table
 *    F7000-F77FF   Mask table (assuming 4 bytes per line, 512 lines)
 *    F7800-F7FFF   ?
 *    F8000-F9FFF   Layer A name table
 *    FA000-FBFFF   Layer A' name table
 *    FC000-FDFFF   Layer B name table
 *    FE000-FFFFF   Layer B' name table
 *
 * Tiles may actually address the entire 1 MB space, although in practice,
 * that would conflict with the other fixed memory regions.
 *
 * Palette
 * -------
 *
 * The palette stores 32768 colors. Each entry is a little endian 32-bit word.
 * The upper 16 bits are unused and the lower 16 bits contain the color:
 *
 *    15                 0
 *     tbbb bbgg gggr rrrr
 *
 * The 't' bit is for transparency. When set, pixels of that color are
 * transparent, unless they are the bottom-most layer.
 *
 * Tile Name Table and Pattern Layout
 * ----------------------------------
 *
 * The name table is a 64x64 array of 16-bit words serving as indices for tile
 * pattern data and the palette. The first 64 words correspond to the first
 * row of tiles, the next 64 to the second row, etc. Although 64x64 entries
 * describes a 512x512 pixel screen, only the upper-left 62x48 tiles are
 * visible when the vertical and horizontal scroll values are 0. Scrolling
 * moves the 496x384 pixel 'window' around, with individual wrapping of the
 * two axes.
 *
 * The data is actually arranged in 32-bit chunks in little endian format, so
 * that tiles 0, 1, 2, and 3 will be stored as 1, 0, 3, 2. Fetching two name
 * table entries as a single 32-bit word places the left tile in the high 16
 * bits and the right tile in the low 16 bits.
 *
 * The format of a name table entry in 4-bit color mode is:
 *
 *    15                 0
 *     jkpp pppp pppp iiii
 *
 * The pattern index is '0ppp pppp pppi iiij'. Multiplying by 32 yields the
 * offset in VRAM at which the tile pattern data is stored. Note that the MSB
 * of the name table entry becomes the LSB of the pattern index. This allows
 * for 32768 4-bit tile patterns, each occupying 32 bytes, which means the
 * whole 1 MB VRAM space can be addressed.
 *
 * The 4-bit pattern data is stored as 8 32-bit words. Each word stores a row
 * of 8 pixels:
 *
 *    31                                     0
 *     aaaa bbbb cccc dddd eeee ffff gggg hhhh
 *
 * 'a' is the left-most pixel data. These 4-bit values are combined with bits
 * from the name table to form a palette index, which determines the final
 * color. For example, for pixel 'a', the 15-bit color index is:
 *
 *      14                0
 *     kpp pppp pppp aaaa
 *
 * Note that index bits are re-used to form the palette index, meaning that
 * the pattern address partly determines the color.
 *
 * In 8-bit color mode, the name table entry looks like:
 *
 *    15                 0
 *     ?ppp pppp iiii iiii
 *
 * The low 15 'p' and 'i' bits together form the pattern index, which must be
 * multiplied by 64 to get the offset. The pattern data now consists of 16 32-
 * bit words, each containing four 8-bit pixels:
 *
 *    31                                     0
 *     aaaa aaaa bbbb bbbb cccc cccc dddd dddd
 *
 * 'a' is the left-most pixel. Each line is therefore comprised of two 32-bit
 * words. The palette index for pixel 'a' is now formed from:
 *
 *    14                0
 *     ppp pppp aaaa aaaa
 *
 * Stencil Mask
 * ------------
 *
 * For any pixel position, there are in fact only two visible layers, despite
 * there being four defined layers. The layers are grouped in pairs: A (the
 * 'primary' layer) and A' (the 'alternate') form one pair, and B and B' form
 * the other. Only one of the primary or alternate layers from each group may
 * be visible at a given position. The 'stencil mask' controls this.
 *
 * The mask table is a bit field organized into 512 (or 384?) lines with each
 * bit controlling four columns (32 pixels). The mask does not appear to be
 * affected by scrolling -- that is, it does not scroll with the underlying
 * tiles, which do so independently. The mask remains fixed.
 *
 * Each mask entry is a little endian 32-bit word. The high 16 bits control
 * A/A' and the low 16 bits control B/B'. Each word controls an entire line
 * (32 pixels per bit, 512 pixels per 16-bit line mask, where the first 16
 * pixels are allocated to the overscan region.) If a bit is set to 1, the
 * pixel from the primary layer is used, otherwise the alternate layer is
 * used when the mask is 0. It is important to remember that the layers may
 * have been scrolled independently. The mask operates on the final resultant
 * two pixels that are determined for each location.
 *
 * Example of a line mask:
 *
 *    31                  15                 0
 *     0111 0000 0000 1111 0000 0000 1111 1111
 *
 * These settings would display layer A' for the first 32 pixels of the line,
 * followed by layer A for the next 96 pixels, A' for the subsequent 256
 * pixels, and A for the final 128 pixels. The first 256 pixels of the line
 * would display layer B' and the second 256 pixels would be from layer B.
 *
 * The stencil mask does not affect layer priorities, which are managed
 * separately regardless of mask settings.
 *
 * Scrolling
 * ---------
 *
 * Each of the four layers can be scrolled independently. Vertical scroll
 * values are stored in the appropriate scroll register and horizontal scroll
 * values can be sourced either from the register (in which case the entire
 * layer will be scrolled uniformly) or from a table in VRAM (which contains
 * independent values for each line).
 *
 * The scroll registers are laid out as:
 *
 *    31                                     0
 *     e??? ???y yyyy yyyy h??? ??xx xxxx xxxx
 *
 * The 'e' bit enables the layer when set. The 'y' bits comprise a vertical
 * scroll value in pixels. The 'x' bits form a horizontal scroll value. If 'h'
 * is set, then the VRAM table (line-by-line scrolling) is used, otherwise the
 * 'x' values are applied to every line. It is also possible that the scroll
 * values use more or less bits, but probably no more than 1.
 *
 * Each line must be wrapped back to the beginning of the same line. Likewise,
 * vertical scrolling wraps around back to the top of the tilemap.
 *
 * The horizontal scroll table is a series of 16-bit little endian words, one
 * for each line beginning at 0. It appears all the values can be used for
 * scrolling (no control bits have been observed). The number of bits actually
 * used by the hardware is irrelevant -- wrapping has the effect of making
 * higher order bits unimportant.
 *
 * Layer Priorities
 * ----------------
 *
 * The layer control register (0x20) contains 4 bits that appear to control
 * layer priorities. It is assumed that the 3D graphics, output by the Real3D
 * pixel processors independently of the tile generator, constitute their own
 * 'layer' and that the 2D tilemaps appear in front or behind. There may be a
 * specific function for each priority bit or the field may be interpreted as a
 * single 4-bit value denoting preset layer orders.
 *
 * Color Offsets
 * -------------
 *
 * Color offsets can be applied to the final RGB color value of every pixel.
 * This is used for effects such as fading to a certain color, lightning (Lost
 * World), etc. The current best guess is that the two registers control each
 * pair (A/A' and B/B') of layers. The format appears to be:
 *
 *    31                                     0
 *     ???? ???? rrrr rrrr gggg gggg bbbb bbbb
 *
 * Where 'r', 'g', and 'b' appear to be signed 8-bit color offsets. Because
 * they exceed the color resolution of the palette, they must be scaled
 * appropriately.
 *
 * Color offset registers are handled in TileGen.cpp. Two palettes are computed
 * -- one for A/A' and another for B/B'. These are passed to the renderer.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "Render2D.h"
#include "GLSLVersion.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

/******************************************************************************
 Shaders
******************************************************************************/

static const char *const vertex_shader_2d[] = {
   GLSL_VERSION_2D,
   "\n",
   "\n",
   "	// outputs\n",
   "	out vec2 fsTexCoord;\n",
   "\n",
   "	void main(void)\n",
   "	{\n",
   "		const vec4 vertices[] = vec4[](vec4(-1.0, -1.0, 0.0, 1.0),\n",
   "										vec4(-1.0,  1.0, 0.0, 1.0),\n",
   "										vec4( 1.0, -1.0, 0.0, 1.0),\n",
   "										vec4( 1.0,  1.0, 0.0, 1.0));\n",
   "\n",
   "		const vec2 texCoords[] = vec2[](vec2(0.0, 1.0), // flip upside down\n",
   "										vec2(0.0, 0.0),\n",
   "										vec2(1.0, 1.0),\n",
   "										vec2(1.0, 0.0));\n",
   "\n",
   "		fsTexCoord = texCoords[gl_VertexID % 4];\n",
   "		gl_Position = vertices[gl_VertexID % 4];\n",
   "	}\n",
   "\n",
   "	",
};

/* After its version and the definition of UPSCALEMODE */
static const char *const fragment_shader_2d[] = {
   "\n",
   "\n",
   "	// inputs\n",
   "	uniform sampler2D tex1;			// texture\n",
   "	in vec2 fsTexCoord;\n",
   "\n",
   "	// outputs\n",
   "	out vec4 fragColor;\n",
   "\n",
   "	#if (UPSCALEMODE == 1)\n",
   "	// smoothstep instead of linear, remapping to a bilinear lookup\n",
   "	vec4 biquintic(sampler2D sampler, vec2 uv)\n",
   "	{\n",
   "		vec2 ts = vec2(textureSize(sampler,0));\n",
   "		uv = uv*ts + 0.5;\n",
   "\n",
   "		vec2 i = floor(uv);\n",
   "		vec2 f = uv - i;\n",
   "		f = f*f*f*(f*(f*6.0-15.0)+10.0) - 0.5;\n",
   "\n",
   "		uv = (i + f)/ts;\n",
   "		return texture(sampler, uv);\n",
   "	}\n",
   "	#endif\n",
   "\n",
   "	#if (UPSCALEMODE == 3)\n",
   "	// 4x4 bicubic filter using 4 bilinear texture lookups\n",
   "	vec4 cubic(float v) {\n",
   "		vec4 n = vec4(1.0, 2.0, 3.0, 4.0) - v;\n",
   "		vec4 s = n * n * n;\n",
   "		float x = s.x;\n",
   "		float y = s.y - 4.0 * s.x;\n",
   "		float z = s.z - 4.0 * s.y + 6.0 * s.x;\n",
   "		float w = 6.0 - x - y - z;\n",
   "		return vec4(x, y, z, w) * (1.0 / 6.0);\n",
   "	}\n",
   "	vec4 bicubic(sampler2D sampler, vec2 uv) {\n",
   "		vec2 invTexSize = 1.0 / vec2(textureSize(sampler,0));\n",
   "		uv = uv * vec2(textureSize(sampler,0)) - 0.5;\n",
   "		vec2 uvi = floor(uv);\n",
   "		vec2 fxy = uv-uvi;\n",
   "		vec4 xcubic = cubic(fxy.x);\n",
   "		vec4 ycubic = cubic(fxy.y);\n",
   "		vec4 c = uvi.xxyy + vec2(-0.5, 1.5).xyxy;\n",
   "		vec4 s = vec4(xcubic.xz + xcubic.yw, ycubic.xz + ycubic.yw);\n",
   "		vec4 offset = c + vec4(xcubic.yw, ycubic.yw) / s;\n",
   "		offset *= invTexSize.xxyy;\n",
   "		vec4 sample0 = texture(sampler, offset.xz);\n",
   "		vec4 sample1 = texture(sampler, offset.yz);\n",
   "		vec4 sample2 = texture(sampler, offset.xw);\n",
   "		vec4 sample3 = texture(sampler, offset.yw);\n",
   "		float sx = s.x / (s.x + s.y);\n",
   "		float sy = s.z / (s.z + s.w);\n",
   "		return mix(mix(sample3, sample2, sx), mix(sample1, sample0, sx), sy);\n",
   "	}\n",
   "	#endif\n",
   "\n",
   "	void main()\n",
   "	{\n",
   "		#if (UPSCALEMODE == 3)\n",
   "		fragColor = bicubic(tex1, fsTexCoord);\n",
   "		#elif (UPSCALEMODE == 1)\n",
   "		fragColor = vec4(biquintic(tex1, fsTexCoord).rgb, texture(tex1, fsTexCoord).a);\n",
   "		#else\n",
   "		fragColor = texture(tex1, fsTexCoord);\n",
   "		#endif\n",
   "	}\n",
   "\n",
   "	",
};

static const char *const vertex_shader_aa[] = {
   GLSL_VERSION_POSTPROCESS,
   "\n",
   "\n",
   "			void main(void)\n",
   "			{\n",
   "				const vec4 vertices[] = vec4[](vec4(-1.0, -1.0, 0.0, 1.0),\n",
   "												vec4(-1.0,  1.0, 0.0, 1.0),\n",
   "												vec4( 1.0, -1.0, 0.0, 1.0),\n",
   "												vec4( 1.0,  1.0, 0.0, 1.0));\n",
   "\n",
   "				gl_Position = vertices[gl_VertexID % 4];\n",
   "			}\n",
   "\n",
   "			",
};

/* After its version and the definitions of aa and CRTCOLORS */
static const char *const fragment_shader_aa[] = {
   "\n",
   "\n",
   "		// inputs\n",
   "		uniform sampler2D tex1;			// base tex\n",
   "\n",
   "		// outputs\n",
   "		out vec4 fragColor;\n",
   "\n",
   "		#if (CRTCOLORS == 1)\n",
   "		const float cgamma = 2.5; // what is the 'real' gamma/EOTF of a japanese arcade CRT of that time? 2.4 or 2.5 is what the net so far agrees on\n",
   "		#elif (CRTCOLORS == 2)\n",
   "		const float cgamma = 2.25;\n",
   "		#elif (CRTCOLORS > 2)\n",
   "		const float cgamma = -1.0;\n",
   "		#endif\n",
   "\n",
   "		// see https://www.retrorgb.com/colour-malarkey.html\n",
   "		// and accompanying matrices https://github.com/danmons/colour_matrix_adaptations/tree/main/csv\n",
   "		#if (CRTCOLORS == 1)\n",
   "		const mat3 colmatrix = mat3(1.3272128334714093, // ARI(D93/9300K) (JP) -> sRGB(D65/6500K) // what can be found in some of the sega or corresponding CRT manuals of the time is a range of ~9700K-10600K, so even cooler than D93\n",
   "									-0.3802108879412366,\n",
   "									-0.1003607696463202,\n",
   "									-0.0241848600268417,\n",
   "									0.9544506228550125,\n",
   "									0.0807358585208939,\n",
   "									-0.0239585810555497,\n",
   "									-0.0409736005706461,\n",
   "									1.4076563728858242);\n",
   "		#elif (CRTCOLORS == 2)\n",
   "		const mat3 colmatrix = mat3(0.9241392201737613, // PVM_20M2U(D93/9300K) (JP) -> sRGB(D65/6500K), gamma 2.25\n",
   "									-0.0690701363506526,\n",
   "									-0.0084279079392561,\n",
   "									0.0231962420140721,\n",
   "									0.9729221778325590,\n",
   "									0.0148832015024337,\n",
   "									-0.0054875731998806,\n",
   "									0.0098220960740544,\n",
   "									1.3383896683854550);\n",
   "		#elif (CRTCOLORS == 3)\n",
   "		const mat3 colmatrix = mat3(0.7822490684754086, // BT601_525_D93 (JP) -> sRGB(D65/6500K), gamma sRGB\n",
   "									0.0506168576073398,\n",
   "									0.0137752498011040,\n",
   "									0.0147968947158740,\n",
   "									0.9741745313046067,\n",
   "									0.0220301953285839,\n",
   "									-0.0013501205469208,\n",
   "									-0.0044076726925543,\n",
   "									1.3484819844991036);\n",
   "		#elif (CRTCOLORS == 4)\n",
   "		const mat3 colmatrix = mat3(0.9395420637732393, // BT601_525 (US) -> sRGB(D65/6500K), gamma sRGB // extremely subtle\n",
   "									0.0501813568598678,\n",
   "									0.0102765793668928,\n",
   "									0.0177722231435608,\n",
   "									0.9657928624969044,\n",
   "									0.0164349143595347,\n",
   "									-0.0016215999431855,\n",
   "									-0.0043697496597356,\n",
   "									1.0059913496029214);\n",
   "		#elif (CRTCOLORS == 5)\n",
   "		const mat3 colmatrix = mat3(1.0440432087628346, // BT601_625 (EUR,AUS) -> sRGB(D65/6500K), gamma sRGB // barely noticeable at all\n",
   "									-0.0440432087628348,\n",
   "									0.0000000000000001,\n",
   "									0.0000000000000000,\n",
   "									1.0000000000000002,\n",
   "									0.0000000000000000,\n",
   "									0.0000000000000000,\n",
   "									0.0117933782840052,\n",
   "									0.9882066217159947);\n",
   "		#endif\n",
   "\n",
   "		vec3 GetTextureValue(sampler2D s)\n",
   "		{\n",
   "			ivec2 texPos	= ivec2(gl_FragCoord.xy /*-vec2(0.5)*/) * aa;\n",
   "			vec3 texColour	= vec3(0.0);\n",
   "\n",
   "			for(int i=0; i < aa; i++) {\n",
   "				for(int j=0; j < aa; j++) {\n",
   "					texColour += texelFetch(s,ivec2(texPos.x+i,texPos.y+j),0).rgb;\n",
   "				}\n",
   "			}\n",
   "\n",
   "			texColour *= 1.0/float(aa * aa);\n",
   "\n",
   "			return texColour;\n",
   "		}\n",
   "\n",
   "		float sRGB(float color)\n",
   "		{\n",
   "			if (color <= 0.0031308)\n",
   "				return 12.92 * color;\n",
   "			else\n",
   "				return 1.055 * pow(color, 1.0/2.4) - 0.055;\n",
   "		}\n",
   "\n",
   "		float invsRGB(float color)\n",
   "		{\n",
   "			if (color <= 0.04045) // 0.03928 ?\n",
   "				return color * (1.0/12.92);\n",
   "			else\n",
   "				return pow(color * (1.0/1.055) + (0.055/1.055), 2.4);\n",
   "		}\n",
   "\n",
   "		void main()\n",
   "		{\n",
   "			vec3 finalColor = GetTextureValue(tex1);\n",
   "\n",
   "			#if (CRTCOLORS != 0)\n",
   "			{\n",
   "				// transform input space to linear space\n",
   "				if (cgamma != -1.0)\n",
   "					finalColor = pow(finalColor, vec3(cgamma));\n",
   "				else\n",
   "					finalColor = vec3(invsRGB(finalColor.r),invsRGB(finalColor.g),invsRGB(finalColor.b));\n",
   "				// do color transformation\n",
   "				finalColor *= colmatrix;\n",
   "				// transform from linear to sRGB output space\n",
   "				finalColor = vec3(sRGB(finalColor.r),sRGB(finalColor.g),sRGB(finalColor.b));\n",
   "			}\n",
   "			#endif\n",
   "\n",
   "			fragColor = vec4(finalColor, 1.0);\n",
   "		}\n",
   "\n",
   "		",
};

static void print_log(GLuint object, bool program)
{
   GLint length    = 0;
   GLsizei written = 0;
   char *log;

   if (program)
      glGetProgramiv(object, GL_INFO_LOG_LENGTH, &length);
   else
      glGetShaderiv(object, GL_INFO_LOG_LENGTH, &length);
   if (length <= 0)
      return;
   log = (char *)malloc((size_t)length);
   if (!log)
      return;
   if (program)
      glGetProgramInfoLog(object, length, &written, log);
   else
      glGetShaderInfoLog(object, length, &written, log);
   printf("%s\n", log);
   free(log);
}

GLuint gl_program_load(const char *const *vertex, unsigned vertex_count, const char *const *fragment,
      unsigned fragment_count)
{
   const GLuint program = glCreateProgram();
   const GLuint vs      = glCreateShader(GL_VERTEX_SHADER);
   const GLuint fs      = glCreateShader(GL_FRAGMENT_SHADER);

   glShaderSource(vs, (GLsizei)vertex_count, (const GLchar **)vertex, NULL);
   glShaderSource(fs, (GLsizei)fragment_count, (const GLchar **)fragment, NULL);
   glCompileShader(vs);
   glCompileShader(fs);
   glAttachShader(program, vs);
   glAttachShader(program, fs);
   glLinkProgram(program);
   print_log(vs, false);
   print_log(fs, false);
   print_log(program, true);

   /* The program keeps them for as long as it is there */
   glDeleteShader(vs);
   glDeleteShader(fs);
   return program;
}

/* A program whose fragment shader begins with @prefix_count strings of its own */
static GLuint load_with_prefix(const char *const *vertex, unsigned vertex_count, const char *const *prefix,
      unsigned prefix_count, const char *const *fragment, unsigned fragment_count)
{
   const char **source = (const char **)malloc((prefix_count + fragment_count) * sizeof(*source));
   GLuint program;

   if (!source)
      return 0;
   memcpy((void *)source, prefix, prefix_count * sizeof(*source));
   memcpy((void *)(source + prefix_count), fragment, fragment_count * sizeof(*source));
   program = gl_program_load(vertex, vertex_count, source, prefix_count + fragment_count);
   free((void *)source);
   return program;
}

/******************************************************************************
 The 2D layers
******************************************************************************/

static void setup_2d(render2d_t *render, bool is_bottom)
{
   if (render->rhi)
      return;     /* the target starts out clear, and tile_draw takes its viewport */

   /* Enable texture mapping and blending */
   glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);  /* alpha of 1.0 is opaque, 0 is transparent */

   /* Disable Z-buffering */
   glDisable(GL_DEPTH_TEST);

   /* Clear everything if requested or just overscan areas for wide screen mode */
   if (is_bottom)
   {
      if (render->aa_target)
         glBindFramebuffer(GL_FRAMEBUFFER, render->aa_target);    /* set target if needed */

      glClearColor(0.0, 0.0, 0.0, 0.0);
      glViewport(0, 0, (GLsizei)render->total_x_pixels, (GLsizei)render->total_y_pixels);
      glDisable(GL_SCISSOR_TEST);   /* scissor is enabled to fix the 2d/3d miss match problem */
      glClear(GL_COLOR_BUFFER_BIT); /* we want to clear outside the scissored areas so must disable it */
      glEnable(GL_SCISSOR_TEST);

      if (render->aa_target)
         glBindFramebuffer(GL_FRAMEBUFFER, 0);                    /* restore target if needed */
   }

   /* If scaling the background (bottom layer) to wide screen, don't preserve
    * the aspect; otherwise constrain and centre the viewport */
   if (render->wide_background && is_bottom)
      glViewport(0, (GLint)render->total_y_pixels - (GLint)render->y_pixels,
            (GLsizei)render->wide_x_pixels, (GLsizei)render->y_pixels);
   else
      glViewport((GLint)(render->x_offset - render->correction),
            (GLint)(render->total_y_pixels - render->y_offset + render->correction) - (GLint)render->y_pixels,
            (GLsizei)render->x_pixels, (GLsizei)render->y_pixels);
}

static void draw_surface(render2d_t *render, int layer)
{
   if (!render->draw[layer] || !render->draw[layer]->used)
      return;     /* no surface yet, or nothing in it */

   if (render->rhi)
   {
      rhi_rect_t rect;

      if (layer == 0 && render->wide_background)
      {
         rect.x      = 0;
         rect.y      = 0;
         rect.width  = (int)render->wide_x_pixels;
         rect.height = (int)render->y_pixels;
      }
      else
      {
         rect.x      = (int)(render->x_offset - render->correction);
         rect.y      = (int)(render->y_offset - render->correction);
         rect.width  = render->x_pixels;
         rect.height = render->y_pixels;
      }
      render->rhi->tile_draw(layer, &rect);
      return;
   }

   if (render->aa_target)
      glBindFramebuffer(GL_FRAMEBUFFER, render->aa_target);    /* set target if needed */

   glUseProgram(render->program);
   glEnable(GL_BLEND);
   glBindVertexArray(render->vao);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D, render->textures[layer]);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   glBindVertexArray(0);
   glDisable(GL_BLEND);
   glUseProgram(0);

   if (render->aa_target)
      glBindFramebuffer(GL_FRAMEBUFFER, 0);                    /* restore target if needed */
}

void render2d_pre_render_frame(render2d_t *render)
{
   int i;

   for (i = 0; i < 2; i++)
   {
      const tilegen_buffer_t *surface = render->draw[i];
      int first                       = 0;
      int count                       = TILEGEN_HEIGHT;

      if (!surface || !surface->used || (surface->version && surface->version == render->uploaded[i]))
         continue;
      if (surface->base && surface->base == render->uploaded[i])
      {
         /* most often a few numbers of a game's display */
         first = surface->first_row;
         count = surface->num_rows;
      }
      if (render->rhi)
      {
         render->uploaded[i] = render->rhi->tile_upload((unsigned)i, surface->data, (unsigned)first, (unsigned)count) ? surface->version : 0;
         continue;
      }
      glPixelStorei(GL_UNPACK_ROW_LENGTH, TILEGEN_WIDTH);   /* skip the non viewable data */
      glBindTexture(GL_TEXTURE_2D, render->textures[i]);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, first, TILEGEN_SHOWN, count, GL_RGBA, GL_UNSIGNED_BYTE,
            surface->data + first * TILEGEN_WIDTH);
      glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
      render->uploaded[i] = surface->version;
   }
}

void render2d_render_frame_bottom(render2d_t *render)
{
   setup_2d(render, true);
   draw_surface(render, 0);
}

void render2d_render_frame_top(render2d_t *render)
{
   setup_2d(render, false);
   draw_surface(render, 1);
}

void render2d_configure(render2d_t *render, unsigned x_offset, unsigned y_offset, unsigned x_res, unsigned y_res,
      unsigned total_x_res, unsigned total_y_res, unsigned aa_target, int upscale_mode)
{
   char define[40];
   const char *prefix[2];
   GLint filter;
   int i;

   /* The layers have more columns and lines than the display, in the same scale */
   render->x_pixels       = (x_res * TILEGEN_SHOWN + 248) / 496;
   render->y_pixels       = (y_res * TILEGEN_HEIGHT + 192) / 384;
   render->x_offset       = x_offset;
   render->y_offset       = y_offset;
   render->total_x_pixels = total_x_res;
   render->total_y_pixels = total_y_res;
   render->wide_x_pixels  = (total_x_res * TILEGEN_SHOWN + 248) / 496;
   render->correction     = (unsigned)(((y_res / 384.) * 2.) + 0.5);  /* for some reason the 2d layer is 2 pixels off the 3D */
   render->aa_target      = aa_target;
   /* At its own size there is nothing to filter */
   render->upscale_mode   = (x_res == 496 && y_res == 384) ? 0 : upscale_mode;

   render->uploaded[0]    = 0;
   render->uploaded[1]    = 0;

   if (render->rhi)
      return;     /* set up by rhi_backend_t.configure */

   if (render->program)
      glDeleteProgram(render->program);
   sprintf(define, "#define UPSCALEMODE %d\n", render->upscale_mode);
   prefix[0]       = GLSL_VERSION_2D;
   prefix[1]       = define;
   render->program = load_with_prefix(vertex_shader_2d, COUNT(vertex_shader_2d), prefix, 2,
         fragment_shader_2d, COUNT(fragment_shader_2d));

   glUseProgram(render->program);
   glUniform1i(glGetUniformLocation(render->program, "tex1"), 0);   /* texture bound to texture unit 0 */
   glUseProgram(0);

   filter = render->upscale_mode == 0 ? GL_NEAREST : GL_LINEAR;
   for (i = 0; i < 2; i++)
   {
      glBindTexture(GL_TEXTURE_2D, render->textures[i]);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
      glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, TILEGEN_SHOWN, TILEGEN_HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   }
}

void render2d_init(render2d_t *render, const rhi_backend_t *rhi)
{
   memset(render, 0, sizeof(*render));
   render->rhi          = rhi;
   render->x_pixels     = 496;
   render->y_pixels     = 384;
   render->upscale_mode = 1;
   if (rhi)
      return;

   glGenVertexArrays(1, &render->vao);
   glBindVertexArray(render->vao);
   /* no states needed since we do it in the shader */
   glBindVertexArray(0);
   glGenTextures(2, render->textures);
}

void render2d_free(render2d_t *render)
{
   if (render->rhi)
      return;

   if (render->program)
      glDeleteProgram(render->program);
   if (render->vao)
      glDeleteVertexArrays(1, &render->vao);
   glDeleteTextures(2, render->textures);
   render->program     = 0;
   render->vao         = 0;
   render->textures[0] = 0;
   render->textures[1] = 0;
}

/******************************************************************************
 Supersampling and CRT colours
******************************************************************************/

#define HAS_PASS(sa) ((sa)->aa > 1 || (sa)->crt_colors != 0)

static void destroy_target(super_aa_t *sa)
{
   if (sa->fbo)
   {
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
      glDeleteFramebuffers(1, &sa->fbo);
   }
   if (sa->fbo_texture)
      glDeleteTextures(1, &sa->fbo_texture);
   sa->fbo         = 0;
   sa->fbo_texture = 0;
}

void super_aa_init(super_aa_t *sa, int aa_value, int crt_colors, const rhi_backend_t *rhi)
{
   char aa_define[40], colors_define[40];
   const char *prefix[3];

   memset(sa, 0, sizeof(*sa));
   sa->rhi        = rhi;
   sa->aa         = aa_value;
   sa->crt_colors = crt_colors;
   if (rhi || !HAS_PASS(sa))
      return;

   sprintf(aa_define, "const int aa = %d;\n", sa->aa);
   sprintf(colors_define, "#define CRTCOLORS %d\n", sa->crt_colors);
   prefix[0]   = GLSL_VERSION_POSTPROCESS;
   prefix[1]   = aa_define;
   prefix[2]   = colors_define;
   sa->program = load_with_prefix(vertex_shader_aa, COUNT(vertex_shader_aa), prefix, 3,
         fragment_shader_aa, COUNT(fragment_shader_aa));

   glUseProgram(sa->program);
   glUniform1i(glGetUniformLocation(sa->program, "tex1"), 0);   /* texture will be bound to unit zero */
   glUseProgram(0);

   glGenVertexArrays(1, &sa->vao);
   glBindVertexArray(sa->vao);
   /* no states needed since we do it in the shader */
   glBindVertexArray(0);
}

void super_aa_free(super_aa_t *sa)
{
   if (sa->rhi)
      return;

   if (sa->program)
      glDeleteProgram(sa->program);
   destroy_target(sa);
   if (sa->vao)
      glDeleteVertexArrays(1, &sa->vao);
   sa->program = 0;
   sa->vao     = 0;
}

void super_aa_resize(super_aa_t *sa, int width, int height)
{
   if (sa->rhi)
      return;     /* rhi_backend_t.configure has the sizes */
   if (!HAS_PASS(sa))
      return;

   destroy_target(sa);

   glGenTextures(1, &sa->fbo_texture);
   glBindTexture(GL_TEXTURE_2D, sa->fbo_texture);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width * sa->aa, height * sa->aa, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);

   glGenFramebuffers(1, &sa->fbo);
   glBindFramebuffer(GL_FRAMEBUFFER, sa->fbo);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sa->fbo_texture, 0);
   glBindFramebuffer(GL_FRAMEBUFFER, 0);

   sa->width  = width;
   sa->height = height;
}

/* The same pass by another renderer, which has the shader: its numbers */
static void draw_rhi(const super_aa_t *sa)
{
   static const float gamma[6] = { 0.0f, 2.5f, 2.25f, -1.0f, -1.0f, -1.0f };
   static const float matrix[6][9] =
   {
      { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f },
      { 1.3272128334714093f, -0.3802108879412366f, -0.1003607696463202f,
        -0.0241848600268417f, 0.9544506228550125f, 0.0807358585208939f,
        -0.0239585810555497f, -0.0409736005706461f, 1.4076563728858242f },
      { 0.9241392201737613f, -0.0690701363506526f, -0.0084279079392561f,
        0.0231962420140721f, 0.9729221778325590f, 0.0148832015024337f,
        -0.0054875731998806f, 0.0098220960740544f, 1.3383896683854550f },
      { 0.7822490684754086f, 0.0506168576073398f, 0.0137752498011040f,
        0.0147968947158740f, 0.9741745313046067f, 0.0220301953285839f,
        -0.0013501205469208f, -0.0044076726925543f, 1.3484819844991036f },
      { 0.9395420637732393f, 0.0501813568598678f, 0.0102765793668928f,
        0.0177722231435608f, 0.9657928624969044f, 0.0164349143595347f,
        -0.0016215999431855f, -0.0043697496597356f, 1.0059913496029214f },
      { 1.0440432087628346f, -0.0440432087628348f, 0.0000000000000001f,
        0.0000000000000000f, 1.0000000000000002f, 0.0000000000000000f,
        0.0000000000000000f, 0.0117933782840052f, 0.9882066217159947f }
   };
   const int c = sa->crt_colors;
   rhi_post_t post;
   int i;

   post.rect[0] = post.rect[1] = -1.0f;
   post.rect[2] = post.rect[3] = 1.0f;
   post.uv[0]   = gamma[c];
   post.uv[1]   = c ? 1.0f : 0.0f;
   post.uv[2]   = 0.0f;
   post.uv[3]   = (float)sa->aa;
   for (i = 0; i < 3; i++)
   {
      post.a[i] = matrix[c][i];
      post.b[i] = matrix[c][3 + i];
      post.c[i] = matrix[c][6 + i];
   }
   post.a[3] = post.b[3] = post.c[3] = 0.0f;
   sa->rhi->resolve(&post);
}

void super_aa_draw(super_aa_t *sa)
{
   if (!HAS_PASS(sa))
      return;     /* the renderers have drawn straight to the output */
   if (sa->rhi)
   {
      draw_rhi(sa);
      return;
   }

   glBindFramebuffer(GL_FRAMEBUFFER, sa->output_target);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_STENCIL_TEST);
   glDisable(GL_SCISSOR_TEST);
   glDisable(GL_BLEND);

   glBindTexture(GL_TEXTURE_2D, sa->fbo_texture);
   glBindVertexArray(sa->vao);
   glViewport(0, 0, sa->width, sa->height);
   glUseProgram(sa->program);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   glUseProgram(0);
   glBindVertexArray(0);
}
