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
 * New3DGL.c
 *
 * New3D's OpenGL (and ES 3) objects and shaders.
 */

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "New3DGL.h"
#include "Graphics/GLSLVersion.h"
#include "Graphics/Render2D.h"
#include "OSD/Logger.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

#define NUM_VERTICES (RHI_ROM_VERTS + 2 * RHI_RAM_VERTS)

/* The uniforms of the mesh program: new3d_gl_t.mesh_loc and their names */
enum mesh_uniform
{
   U_TEXTURE_BANK0 = 0,
   U_TEXTURE_BANK1,
   U_TEXTURE_PAGE,
   U_TEXTURE_ENABLED,
   U_MICRO_TEXTURE,
   U_TEXTURE_ALPHA,
   U_ALPHA_TEST,
   U_MICRO_MIN_LOD,
   U_MICRO_ID,
   U_TEX_INFO,
   U_TEX_TYPE,
   U_TEXTURE_INVERTED,
   U_WRAP_MODE,
   U_TRANS_LAYER,
   U_LAYER_DEPTH_BIAS,
   U_FOG_INTENSITY,
   U_FOG_DENSITY,
   U_FOG_START,
   U_FOG_COLOUR,
   U_FOG_ATTENUATION,
   U_FOG_AMBIENT,
   U_LIGHTING,
   U_LIGHT_ENABLED,
   U_SUN_CLAMP,
   U_INTENSITY_CLAMP,
   U_SHININESS,
   U_SPECULAR_VALUE,
   U_SPECULAR_ENABLED,
   U_FIXED_SHADING,
   U_SMOOTH_SHADING,
   U_TRANSLATOR_MAP,
   U_SPOT_ELLIPSE,
   U_SPOT_RANGE,
   U_SPOT_COLOUR,
   U_SPOT_FOG_COLOUR,
   U_MODEL_SCALE,
   U_NODE_ALPHA,
   U_PROJECTION,
   U_MODEL_MATRIX,
   U_STEP15_LUMINOUS,
   U_EDGE_AA,
   U_TRANS_EDGE,
   U_COTA,
   NUM_MESH_UNIFORMS
};

static const char *const mesh_uniform_names[] = {
   "textureBank[0]",
   "textureBank[1]",
   "texturePage",
   "textureEnabled",
   "microTexture",
   "textureAlpha",
   "alphaTest",
   "microTextureMinLOD",
   "microTextureID",
   "baseTexInfo",
   "baseTexType",
   "textureInverted",
   "textureWrapMode",
   "transLayer",
   "layerDepthBias",
   "fogIntensity",
   "fogDensity",
   "fogStart",
   "fogColour",
   "fogAttenuation",
   "fogAmbient",
   "lighting",
   "lightEnabled",
   "sunClamp",
   "intensityClamp",
   "shininess",
   "specularValue",
   "specularEnabled",
   "fixedShading",
   "smoothShading",
   "translatorMap",
   "spotEllipse",
   "spotRange",
   "spotColor",
   "spotFogColor",
   "modelScale",
   "nodeAlpha",
   "projMat",
   "modelMat",
   "step15Luminous",
   "edgeAA",
   "transEdge",
   "cota"
};

typedef char mesh_uniforms_have_names[COUNT(mesh_uniform_names) == NUM_MESH_UNIFORMS ? 1 : -1];
typedef char mesh_uniforms_have_room[NUM_MESH_UNIFORMS <= sizeof(((new3d_gl_t *)0)->mesh_loc) / sizeof(GLint) ? 1 : -1];

/* The inputs of the vertex shaders of the scene */
static const struct
{
   const char *name;
   GLint size;
   GLenum type;
   GLboolean normalized;
   size_t offset;
} mesh_attributes[] = {
   { "inVertex",     4, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, position)     },
   { "inNormal",     3, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, normal)       },
   { "inTexCoord",   2, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, tex_coord)    },
   { "inColour",     4, GL_UNSIGNED_BYTE, GL_TRUE,  offsetof(rhi_vertex_t, colour)       },
   { "inFaceNormal", 3, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, face_normal)  },
   { "inFixedShade", 1, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, fixed_shade)  },
   { "inTextureNP",  1, GL_FLOAT,         GL_FALSE, offsetof(rhi_vertex_t, texture_np)   }
};

/******************************************************************************
 Shaders
******************************************************************************/

/* The scene, with quads as two triangles */
static const char *const mesh_vertex_shader[] = {
   GLSL_VERSION_R3D,
   "\n",
   "\n",
   "\n",
   "// uniforms\n",
   "uniform float	modelScale;\n",
   "uniform float	nodeAlpha;\n",
   "uniform float	cota;\n",
   "uniform mat4	modelMat;\n",
   "uniform mat4	projMat;\n",
   "uniform highp float	layerDepthBias;\n",
   "uniform bool	translatorMap;\n",
   "\n",
   "// attributes\n",
   "in vec4		inVertex;\n",
   "in vec3		inNormal;\n",
   "in vec2		inTexCoord;\n",
   "in vec3		inFaceNormal;		// used to emulate r3d culling \n",
   "in float	inFixedShade;\n",
   "in vec4		inColour;\n",
   "in float	inTextureNP;\n",
   "\n",
   "// outputs to fragment shader\n",
   "out vec3	fsViewVertex;\n",
   "out vec3	fsViewNormal;		// per vertex normal vector\n",
   "out vec2	fsTexCoord;\n",
   "out vec4	fsColor;\n",
   "out float	fsFixedShade;\n",
   "out float	fsDiscardPoly;		// can't have varying bool (glsl spec)\n",
   "out float	fsLODBase;\n",
   "out vec3	fsEdge;\n",
   "\n",
   "vec4 GetColour(vec4 colour)\n",
   "{\n",
   "	vec4 c = colour;\n",
   "\n",
   "	if(translatorMap) {\n",
   "		c.rgb *= 16.0;\n",
   "	}\n",
   "\n",
   "	c.a *= nodeAlpha;\n",
   "\n",
   "	return c;\n",
   "}\n",
   "\n",
   "float CalcBackFace(in vec3 viewVertex)\n",
   "{\n",
   "	vec3 vt = viewVertex; // - vec3(0.0);\n",
   "	vec3 vn = mat3(modelMat) * inFaceNormal;\n",
   "\n",
   "	// dot product of face normal with view direction\n",
   "	return dot(vt, vn);\n",
   "}\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "	vec4 position	= vec4(inVertex.xyz, 1.0);\n",
   "	int corner		= int(inVertex.w);		// see RHI_VERTEX_CORNER\n",
   "\n",
   "	fsViewVertex	= (modelMat * position).xyz;\n",
   "	fsViewNormal	= (mat3(modelMat) / modelScale) * inNormal;\n",
   "	fsDiscardPoly	= CalcBackFace(fsViewVertex);\n",
   "	fsColor			= GetColour(inColour);\n",
   "	fsTexCoord		= inTexCoord;\n",
   "	fsFixedShade	= inFixedShade;\n",
   "	fsLODBase		= fsDiscardPoly * -cota * inTextureNP;\n",
   "	gl_Position		= (projMat * modelMat) * position;\n",
   "#ifdef EARLY_DEPTH\n",
   "	gl_Position.z	*= layerDepthBias;		// the rasterizer's depth is the one that is stored\n",
   "#endif\n",
   "\n",
   "	// 1 at one of the corners each, 0 on the side opposite. Linear on the screen when divided by w again\n",
   "	fsEdge			= vec3((corner & 3) == 0 ? 1.0 : 0.0, (corner & 3) == 1 ? 1.0 : 0.0, (corner & 3) == 2 ? 1.0 : 0.0);\n",
   "	if(corner >= 8) {\n",
   "		fsEdge.z = 4.0;\n",
   "	}\n",
   "	else if(corner >= 4) {\n",
   "		fsEdge.y = 4.0;\n",
   "	}\n",
   "	fsEdge			*= gl_Position.w;\n",
   "}\n",
};

static const char *const mesh_fragment_shader[] = {
   GLSL_VERSION_R3D,
   "\n",
   "\n",
   "\n",
   "uniform usampler2D textureBank[2];			// entire texture sheet\n",
   "\n",
   "// texturing\n",
   "uniform bool	textureEnabled;\n",
   "uniform bool	microTexture;\n",
   "uniform float	microTextureMinLOD;\n",
   "uniform int		microTextureID;\n",
   "uniform ivec4	baseTexInfo;		// x/y are x,y positions in the texture sheet. z/w are with and height\n",
   "uniform int		baseTexType;\n",
   "uniform bool	textureInverted;\n",
   "uniform bool	textureAlpha;\n",
   "uniform bool	alphaTest;\n",
   "uniform bool	transEdge;			// edge on translucency: the edge of a contour texture keeps its alpha\n",
   "uniform bool	transLayer;			// the translucency pattern of the polygon\n",
   "uniform ivec2	textureWrapMode;\n",
   "uniform int		texturePage;\n",
   "\n",
   "// general\n",
   "uniform vec3	fogColour;\n",
   "uniform vec4	spotEllipse;		// spotlight ellipse position: .x=X position (screen coordinates), .y=Y position, .z=half-width, .w=half-height)\n",
   "uniform vec2	spotRange;			// spotlight Z range: .x=start (viewspace coordinates), .y=limit\n",
   "uniform vec3	spotColor;			// spotlight RGB color\n",
   "uniform vec3	spotFogColor;		// spotlight RGB color on fog\n",
   "uniform vec3	lighting[2];		// lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)\n",
   "uniform bool	lightEnabled;		// lighting enabled (1.0) or luminous (0.0), drawn at full intensity\n",
   "uniform bool	sunClamp;			// not used by daytona and la machine guns\n",
   "uniform bool	intensityClamp;		// some games such as daytona and \n",
   "uniform bool	specularEnabled;	// specular enabled\n",
   "uniform float	specularValue;		// specular coefficient\n",
   "uniform float	shininess;			// specular shininess\n",
   "uniform float	fogIntensity;\n",
   "uniform float	fogDensity;\n",
   "uniform float	fogStart;\n",
   "uniform float	fogAttenuation;\n",
   "uniform float	fogAmbient;\n",
   "uniform bool	fixedShading;\n",
   "uniform bool	smoothShading;\n",
   "uniform highp float	layerDepthBias;		// PRO-1000: >1.0 pulls layered polys towards the viewer (reverse z)\n",
   "uniform bool	step15Luminous;\n",
   "uniform bool	edgeAA;\n",
   "\n",
   "// matrices (shared with vertex shader - must be highp in both to match vertex precision)\n",
   "uniform highp mat4	projMat;\n",
   "\n",
   "//interpolated inputs from vertex shader - must match vertex shader out precision (highp)\n",
   "in highp vec3	fsViewVertex;\n",
   "in highp vec3	fsViewNormal;		// per vertex normal vector\n",
   "in highp vec2	fsTexCoord;\n",
   "in highp vec4	fsColor;\n",
   "in highp float	fsFixedShade;\n",
   "in highp float	fsDiscardPoly;\n",
   "in highp float	fsLODBase;\n",
   "in highp vec3	fsEdge;\n",
   "\n",
   "//outputs\n",
   "layout(location = 0) out vec4 out0;\n",
   "\n",
   "// forward declarations (see common file)\n",
   "\n",
   "float CalcFog();\n",
   "void Step15Luminous(inout vec4 colour);\n",
   "vec4 GetTextureValue();\n",
   "void WriteOutputs(vec4 colour);\n",
   "bool IsLeftOut(float alpha);\n",
   "void NearEdge(float at, vec2 slope);\n",
   "float Sqr(float a);\n",
   "float SqrLength(vec2 a);\n",
   "void ComputeSpotlight(vec4 spotEllipse, vec2 spotRange, float viewZ, out float lobeEffect, out float lobeFogEffect);\n",
   "\n",
   "// @at: 0 on the sides of the triangle\n",
   "void FindEdges(vec3 at, vec3 dx, vec3 dy)\n",
   "{\n",
   "	for(int i=0; i<3; i++) {\n",
   "		NearEdge(at[i], vec2(dx[i], dy[i]));\n",
   "	}\n",
   "}\n",
   "\n",
   "void main()\n",
   "{\n",
   "	vec4 tex1Data;\n",
   "	vec4 colData;\n",
   "	vec4 finalData;\n",
   "	vec4 fogData;\n",
   "\n",
   "	if(edgeAA) {\n",
   "		vec3 at	= fsEdge * gl_FragCoord.w;\n",
   "		FindEdges(at, dFdx(at), dFdy(at));\n",
   "	}\n",
   "\n",
   "	if(fsDiscardPoly > 0.0 || IsLeftOut(fsColor.a)) {\n",
   "		discard;		//emulate back face culling here\n",
   "	}\n",
   "\n",
   "#ifndef EARLY_DEPTH\n",
   "	gl_FragDepth = projMat[3][2] * gl_FragCoord.w * layerDepthBias;\n",
   "#endif\n",
   "\n",
   "	fogData = vec4(fogColour.rgb * fogAmbient, CalcFog());\n",
   "	tex1Data = vec4(1.0, 1.0, 1.0, 1.0);\n",
   "\n",
   "	if(textureEnabled) {\n",
   "		tex1Data = GetTextureValue();\n",
   "	}\n",
   "\n",
   "	colData = fsColor;\n",
   "	Step15Luminous(colData);			// no-op for step 2.0+\n",
   "	finalData = tex1Data * colData;\n",
   "\n",
   "	if (finalData.a < (1.0/32.0) || IsLeftOut(finalData.a)) {		// basically chuck out any totally transparent pixels value = 1/16 the smallest transparency level h/w supports\n",
   "		discard;\n",
   "	}\n",
   "\n",
   "	float lobeEffect;\n",
   "	float lobeFogEffect;\n",
   "	ComputeSpotlight(spotEllipse, spotRange, fsViewVertex.z, lobeEffect, lobeFogEffect);\n",
   "\n",
   "	if (lightEnabled) {\n",
   "		vec3   lightIntensity;\n",
   "		vec3   sunVector;     // sun lighting vector (as reflecting away from vertex)\n",
   "		float  sunFactor;     // sun light projection along vertex normal (0.0 to 1.0)\n",
   "\n",
   "		// Sun angle\n",
   "		sunVector = lighting[0];\n",
   "\n",
   "		// Compute diffuse factor for sunlight\n",
   "		if(fixedShading) {\n",
   "			sunFactor = fsFixedShade;\n",
   "		}\n",
   "		else {\n",
   "			sunFactor = dot(sunVector, fsViewNormal);\n",
   "		}\n",
   "\n",
   "		// Clamp ceil, fix for upscaled models without \"modelScale\" defined\n",
   "		sunFactor = clamp(sunFactor,-1.0,1.0);\n",
   "\n",
   "		// Optional clamping, value is allowed to be negative\n",
   "		// We suspect that translucent polygons are always clamped (e.g. lasers in Daytona 2)\n",
   "		if(sunClamp || finalData.a<0.999) {\n",
   "			sunFactor = max(sunFactor,0.0);\n",
   "		}\n",
   "\n",
   "		// Total light intensity: sum of all components \n",
   "		lightIntensity = vec3(sunFactor*lighting[1].x + lighting[1].y);   // diffuse + ambient\n",
   "\n",
   "		lightIntensity += spotColor*lobeEffect;\n",
   "\n",
   "		// Upper clamp is optional, step 1.5+ games will drive brightness beyond 100%\n",
   "		if(intensityClamp) {\n",
   "			lightIntensity = min(lightIntensity,1.0);\n",
   "		}\n",
   "\n",
   "		finalData.rgb *= lightIntensity;\n",
   "\n",
   "		// for now assume fixed shading doesn't work with specular\n",
   "		if (specularEnabled) {\n",
   "\n",
   "			float specularFactor;\n",
   "\n",
   "			if (smoothShading)\n",
   "			{\n",
   "				// Always clamp floor to zero\n",
   "				float NdotL = max(0.0, sunFactor);\n",
   "\n",
   "				const float expIndex[4]  = float[4](8.0, 16.0, 32.0, 64.0);\n",
   "				const float multIndex[4] = float[4](1.6, 1.6, 2.4, 3.2);\n",
   "				float exponent = expIndex[int(shininess)];\n",
   "\n",
   "				specularFactor = pow(NdotL, exponent);\n",
   "				specularFactor *= multIndex[int(shininess)];\n",
   "			}\n",
   "			else\n",
   "			{\n",
   "				// flat shaded polys use Phong reflection model (R dot V) without any exponent or multiplier\n",
   "				// V = (0.0, 0.0, 1.0) is used by Model 3 as a fast approximation, so R dot V = R.z\n",
   "				vec3 R = reflect(-sunVector, fsViewNormal);\n",
   "				specularFactor = max(0.0, R.z);\n",
   "			}\n",
   "\n",
   "			specularFactor *= specularValue;\n",
   "			specularFactor *= lighting[1].x;\n",
   "\n",
   "			if (colData.a < 1.0) {\n",
   "				/// Specular hi-light affects translucent polygons alpha channel ///\n",
   "				finalData.a = max(finalData.a, specularFactor);\n",
   "			}\n",
   "\n",
   "			finalData.rgb += specularFactor;\n",
   "		}\n",
   "	}\n",
   "\n",
   "	// Final clamp: we need it for proper shading in dimmed light and dark ambients\n",
   "	finalData.rgb = min(finalData.rgb, vec3(1.0));\n",
   "\n",
   "	// Spotlight on fog\n",
   "	vec3 lSpotFogColor = spotFogColor * fogAttenuation * fogColour.rgb * lobeFogEffect;\n",
   "\n",
   "	// Fog & spotlight applied\n",
   "	finalData.rgb = mix(finalData.rgb, fogData.rgb + lSpotFogColor, fogData.a);\n",
   "\n",
   "	// Write outputs to colour buffers\n",
   "	WriteOutputs(finalData);\n",
   "}\n",
};

/* What both fragment shaders of the scene end with */
static const char *const mesh_fragment_common[] = {
   "\n",
   "\n",
   "// Where the four channels of the texture's format are in the sixteen bits, and how many bits\n",
   "// each has. The same for all texels of a draw, which has them decoded without a branch, and\n",
   "// scaled to 1 after they are filtered.\n",
   "ivec4	texelShift;\n",
   "int		texelBits		= 4;\n",
   "uint	texelClear		= 0u;		// the last channel of a transparent texel. Others are opaque then.\n",
   "bool	texelIsClear	= true;		// there is such a value, or else the last channel is the alpha\n",
   "\n",
   "void SetTexelFormat(int type)\n",
   "{\n",
   "	if(type==0) {				// T1RGB5. The alpha is its highest bit alone.\n",
   "		texelShift		= ivec4(10, 5, 0, 15);\n",
   "		texelBits		= 5;\n",
   "		texelClear		= 1u;\n",
   "	}\n",
   "	else if(type==7) {			// RGBA4\n",
   "		texelShift		= ivec4(12, 8, 4, 0);\n",
   "		texelIsClear	= false;\n",
   "	}\n",
   "	else if(type<=4) {			// L4A4 and A4L4, low or high byte\n",
   "		int low			= type >= 3 ? 8 : 0;\n",
   "		texelShift		= (type & 1) != 0 ? ivec4(low, low, low, low + 4) : ivec4(low + 4, low + 4, low + 4, low);\n",
   "		texelIsClear	= false;\n",
   "	}\n",
   "	else if(type<=6) {			// L8, low or high byte: white is transparent\n",
   "		texelShift		= ivec4(type == 6 ? 8 : 0);\n",
   "		texelBits		= 8;\n",
   "		texelClear		= 255u;\n",
   "	}\n",
   "	else {						// L4, one of four nibbles: white is transparent\n",
   "		texelShift		= ivec4((type - 8) * 4);\n",
   "		texelClear		= 15u;\n",
   "	}\n",
   "}\n",
   "\n",
   "#ifdef GL_ES\n",
   "uint TexelBits(uint value, int shift)\n",
   "{\n",
   "	return (value >> shift) & ((1u << texelBits) - 1u);\n",
   "}\n",
   "#else\n",
   "#define TexelBits(value, shift) bitfieldExtract(value, shift, texelBits)\n",
   "#endif\n",
   "\n",
   "vec4 DecodeTexel(uint value)\n",
   "{\n",
   "	uint a	= TexelBits(value, texelShift.a);\n",
   "	vec4 c	= vec4(float(TexelBits(value, texelShift.r)), float(TexelBits(value, texelShift.g)),\n",
   "				float(TexelBits(value, texelShift.b)), float(a));\n",
   "\n",
   "	if(texelIsClear) {\n",
   "		c.a = a == texelClear ? 0.0 : 255.0;\n",
   "	}\n",
   "	return c;\n",
   "}\n",
   "\n",
   "// hardware testing would be useful because i don't know exactly what happens if you try to read outside the texture sheet\n",
   "// wrap around is a good guess\n",
   "ivec2 WrapTexCoords(ivec2 coordinate, int level)\n",
   "{\n",
   "	ivec2 newCoord;\n",
   "	newCoord.x = coordinate.x & (2047 >> level);\n",
   "	newCoord.y = coordinate.y & (1023 >> level);\n",
   "\n",
   "	return newCoord;\n",
   "}\n",
   "\n",
   "ivec2 GetTextureSize(int level, ivec2 size)\n",
   "{\n",
   "	int mipDivisor = 1 << level;\n",
   "\n",
   "	return size / mipDivisor;\n",
   "}\n",
   "\n",
   "ivec2 GetTexturePosition(int level, ivec2 pos)\n",
   "{\n",
   "	int mipDivisor = 1 << level;\n",
   "\n",
   "	ivec2 retPos;\n",
   "	retPos.x = pos.x / mipDivisor;\n",
   "	retPos.y = pos.y / mipDivisor;\n",
   "\n",
   "	return retPos;\n",
   "}\n",
   "\n",
   "ivec2 GetMicroTexturePos(int id)\n",
   "{\n",
   "	const int xCoords[8] = int[](0, 0, 128, 128, 0, 0, 128, 128);\n",
   "	const int yCoords[8] = int[](0, 128, 0, 128, 256, 384, 256, 384);\n",
   "\n",
   "	return ivec2(xCoords[id],yCoords[id]);\n",
   "}\n",
   "\n",
   "// What the wrap modes other than repeat do to a coordinate\n",
   "float WrapCoord(int wrapMode, float u)\n",
   "{\n",
   "	if(wrapMode==0) {							// repeat\n",
   "		return u;\n",
   "	}\n",
   "	if(wrapMode==1) {							// repeat + clamp\n",
   "		return fract(u);\n",
   "	}\n",
   "	return floor(mod(u, 2.0)) > 0.0 ? 1.0 - fract(u) : fract(u);	// mirror + mirror clamp: the edge pixels are repeated anyway\n",
   "}\n",
   "\n",
   "// The two texels a coordinate, in texels, falls between. The sizes are powers of two.\n",
   "ivec2 WrapTexels(int wrapMode, int size, int first)\n",
   "{\n",
   "	if(wrapMode==0) {\n",
   "		return ivec2(first, first + 1) & (size - 1);\n",
   "	}\n",
   "	return ivec2(max(first, 0), min(first + 1, size - 1));\n",
   "}\n",
   "\n",
   "vec4 texBiLinear(usampler2D texSampler, ivec2 wrapMode, ivec2 texSize, ivec2 texPos, vec2 texCoord, int level)\n",
   "{\n",
   "	vec2 at		= texCoord * vec2(texSize) - 0.5;\n",
   "	vec2 whole	= floor(at);\n",
   "	float a		= at.x - whole.x;\n",
   "	float b		= at.y - whole.y;\n",
   "	ivec2 x		= WrapTexels(wrapMode.x, texSize.x, int(whole.x));\n",
   "	ivec2 y		= WrapTexels(wrapMode.y, texSize.y, int(whole.y));\n",
   "\n",
   "	vec4 p0q0 = DecodeTexel(texelFetch(texSampler, WrapTexCoords(texPos + ivec2(x.x, y.x), level), level).r);\n",
   "	vec4 p1q0 = DecodeTexel(texelFetch(texSampler, WrapTexCoords(texPos + ivec2(x.y, y.x), level), level).r);\n",
   "	vec4 p0q1 = DecodeTexel(texelFetch(texSampler, WrapTexCoords(texPos + ivec2(x.x, y.y), level), level).r);\n",
   "	vec4 p1q1 = DecodeTexel(texelFetch(texSampler, WrapTexCoords(texPos + ivec2(x.y, y.y), level), level).r);\n",
   "\n",
   "	if(alphaTest) {\n",
   "		if(p0q0.a > p1q0.a)		{ p1q0.rgb = p0q0.rgb; }\n",
   "		if(p0q0.a > p0q1.a)		{ p0q1.rgb = p0q0.rgb; }\n",
   "\n",
   "		if(p1q0.a > p0q0.a)		{ p0q0.rgb = p1q0.rgb; }\n",
   "		if(p1q0.a > p1q1.a)		{ p1q1.rgb = p1q0.rgb; }\n",
   "\n",
   "		if(p0q1.a > p0q0.a)		{ p0q0.rgb = p0q1.rgb; }\n",
   "		if(p0q1.a > p1q1.a)		{ p1q1.rgb = p0q1.rgb; }\n",
   "\n",
   "		if(p1q1.a > p0q1.a)		{ p0q1.rgb = p1q1.rgb; }\n",
   "		if(p1q1.a > p1q0.a)		{ p1q0.rgb = p1q1.rgb; }\n",
   "	}\n",
   "\n",
   "	// Interpolation in X direction.\n",
   "	vec4 pInterp_q0 = mix( p0q0, p1q0, a ); // Interpolates top row in X direction.\n",
   "	vec4 pInterp_q1 = mix( p0q1, p1q1, a ); // Interpolates bottom row in X direction.\n",
   "\n",
   "	return mix( pInterp_q0, pInterp_q1, b ); // Interpolate in Y direction.\n",
   "}\n",
   "\n",
   "vec4 GetTextureValue()\n",
   "{\n",
   "	float lod = -log2(gl_FragCoord.w * gl_FragCoord.w * fsLODBase);\n",
   "	float numLevels = floor(log2(min(float(baseTexInfo.z), float(baseTexInfo.w)))) - 1.0;	// r3d only generates down to 2:2 for square textures, otherwise its the min dimension\n",
   "	float fLevel = clamp(lod, 0.0, numLevels);\n",
   "\n",
   "	int iLevel = int(fLevel);\n",
   "	vec2 coord = vec2(WrapCoord(textureWrapMode.x, fsTexCoord.x), WrapCoord(textureWrapMode.y, fsTexCoord.y));\n",
   "\n",
   "	SetTexelFormat(baseTexType);\n",
   "\n",
   "	ivec2 tex1Pos = GetTexturePosition(iLevel, baseTexInfo.xy);\n",
   "	ivec2 tex1Size = GetTextureSize(iLevel, baseTexInfo.zw);\n",
   "#ifdef ANDROID\n",
   "	// GLES3: sampler arrays must use constant-integral-expression indices.\n",
   "	// A uniform int is not a constant expression, so we branch explicitly.\n",
   "	vec4 tex1Data = (texturePage == 0)\n",
   "		? texBiLinear(textureBank[0], textureWrapMode, tex1Size, tex1Pos, coord, iLevel)\n",
   "		: texBiLinear(textureBank[1], textureWrapMode, tex1Size, tex1Pos, coord, iLevel);\n",
   "#else\n",
   "	vec4 tex1Data = texBiLinear(textureBank[texturePage], textureWrapMode, tex1Size, tex1Pos, coord, iLevel);\n",
   "#endif\n",
   "\n",
   "	// init second texel with blank data to avoid any potentially undefined behavior\n",
   "	vec4 tex2Data = vec4(0.0);\n",
   "\n",
   "	float blendFactor = 0.0;\n",
   "\n",
   "	// if LOD < 0, no need to blend with next mipmap level; slight performance boost\n",
   "	//  while at it, just generalize to all cases where only one mip level needs to be touched\n",
   "	float ffL = fract(fLevel);\n",
   "	if (ffL > 0.0)\n",
   "	{\n",
   "		ivec2 tex2Pos = GetTexturePosition(iLevel+1, baseTexInfo.xy);\n",
   "		ivec2 tex2Size = GetTextureSize(iLevel+1, baseTexInfo.zw);\n",
   "#ifdef ANDROID\n",
   "		tex2Data = (texturePage == 0)\n",
   "			? texBiLinear(textureBank[0], textureWrapMode, tex2Size, tex2Pos, coord, iLevel+1)\n",
   "			: texBiLinear(textureBank[1], textureWrapMode, tex2Size, tex2Pos, coord, iLevel+1);\n",
   "#else\n",
   "		tex2Data = texBiLinear(textureBank[texturePage], textureWrapMode, tex2Size, tex2Pos, coord, iLevel+1);\n",
   "#endif\n",
   "\n",
   "		blendFactor = ffL;\n",
   "	}\n",
   "	else if (microTexture && lod < 0.0)\n",
   "	{\n",
   "		vec4 scaleIndex = vec4(2.0, 4.0, 16.0, 256.0);		// unsure if minLOD=4 has 256x scale? No games appear to use it\n",
   "		vec2 scale = (vec2(baseTexInfo.zw) / 128.0) * scaleIndex[int(microTextureMinLOD)];\n",
   "\n",
   "		// microtextures are always 128x128 and only use LOD 0 mipmap\n",
   "		ivec2 tex2Pos = GetMicroTexturePos(microTextureID);\n",
   "#ifdef ANDROID\n",
   "		tex2Data = (texturePage == 0)\n",
   "			? texBiLinear(textureBank[1], ivec2(0), ivec2(128), tex2Pos, fsTexCoord * scale, 0)\n",
   "			: texBiLinear(textureBank[0], ivec2(0), ivec2(128), tex2Pos, fsTexCoord * scale, 0);\n",
   "#else\n",
   "		tex2Data = texBiLinear(textureBank[(texturePage+1)&1], ivec2(0), ivec2(128), tex2Pos, fsTexCoord * scale, 0);\n",
   "#endif\n",
   "\n",
   "		blendFactor = -lod * exp2(-microTextureMinLOD) * 0.5;\n",
   "		blendFactor = min(blendFactor, 0.5);\n",
   "	}\n",
   "\n",
   "	tex1Data = mix(tex1Data, tex2Data, blendFactor);\n",
   "	tex1Data.rgb *= texelBits == 4 ? 1.0 / 15.0 : (texelBits == 5 ? 1.0 / 31.0 : 1.0 / 255.0);\n",
   "	tex1Data.a   *= texelIsClear ? 1.0 / 255.0 : 1.0 / 15.0;\n",
   "\n",
   "	if(textureInverted) {\n",
   "		tex1Data.rgb = vec3(1.0) - tex1Data.rgb;\n",
   "	}\n",
   "\n",
   "	// contour: a 1 bit test, what passes is opaque\n",
   "	if (alphaTest && !transEdge) {\n",
   "		if (tex1Data.a < (32.0/255.0)) {\n",
   "			discard;\n",
   "		}\n",
   "		tex1Data.a = 1.0;\n",
   "	}\n",
   "\n",
   "	if (textureAlpha == false && alphaTest == false) {\n",
   "		tex1Data.a = 1.0;\n",
   "	}\n",
   "\n",
   "	return tex1Data;\n",
   "}\n",
   "\n",
   "void Step15Luminous(inout vec4 colour)\n",
   "{\n",
   "	// luminous polys seem to behave very differently on step 1.5 hardware\n",
   "	// when fixed shading is enabled the colour is modulated by the vp ambient + fixed shade value\n",
   "	// when disabled it appears to be multiplied by 1.5, presumably to allow a higher range\n",
   "	if(step15Luminous) {\n",
   "		if(!lightEnabled) {\n",
   "			if(fixedShading) {\n",
   "				colour.rgb *= 1.0 + fsFixedShade + lighting[1].y;\n",
   "			}\n",
   "			else {\n",
   "				colour.rgb *= 1.5;\n",
   "			}\n",
   "		}\n",
   "	}\n",
   "}\n",
   "\n",
   "float CalcFog()\n",
   "{\n",
   "	float z		= -fsViewVertex.z;\n",
   "	float fog	= fogIntensity * clamp(fogStart + z * fogDensity, 0.0, 1.0);\n",
   "\n",
   "	return fog;\n",
   "}\n",
   "\n",
   "float Sqr(float a)\n",
   "{\n",
   "	return a*a;\n",
   "}\n",
   "\n",
   "float SqrLength(vec2 a)\n",
   "{\n",
   "	return a.x*a.x + a.y*a.y;\n",
   "}\n",
   "\n",
   "// Computes spotlight lobe + fog lobe effects\n",
   "// ------------------------------------------------------------\n",
   "// Inputs:\n",
   "//   spotEllipse   - vec4(center.xy, radius.xy)\n",
   "//   spotRange     - vec2(startZ, extent)\n",
   "//   viewZ         - fsViewVertex.z\n",
   "//\n",
   "// Outputs:\n",
   "//   lobeEffect    - spotlight intensity\n",
   "//   lobeFogEffect - spotlight on fog intensity\n",
   "// ------------------------------------------------------------\n",
   "void ComputeSpotlight(vec4 spotEllipse, vec2 spotRange, float viewZ,\n",
   "    out float lobeEffect, \n",
   "	out float lobeFogEffect)\n",
   "{\n",
   "    // Ellipse falloff\n",
   "    float ellipse = SqrLength((gl_FragCoord.xy - spotEllipse.xy) / spotEllipse.zw);\n",
   "    ellipse = 1.0 - ellipse;\n",
   "    ellipse = max(0.0, ellipse);\n",
   "\n",
   "    // Spotlight enable\n",
   "    float enable = step(spotRange.x, -viewZ);\n",
   "\n",
   "    // Spotlight range falloff\n",
   "    float range = 0.0;\n",
   "\n",
   "    if (spotRange.y != 0.0) {\n",
   "        float absExtent = abs(spotRange.y);\n",
   "\n",
   "        float d = spotRange.x + absExtent + viewZ;\n",
   "        d = min(d, 0.0);\n",
   "\n",
   "        float inv_r = 1.0 / (1.0 + absExtent);\n",
   "\n",
   "        // inverse-linear falloff\n",
   "        range = 1.0 / Sqr(d * inv_r - 1.0);\n",
   "        range *= enable;\n",
   "    }\n",
   "\n",
   "    // Final outputs\n",
   "    lobeEffect    = range * ellipse;\n",
   "    lobeFogEffect = enable * ellipse;\n",
   "}\n",
   "\n",
   "// As the Real3D: a translucent pixel is only drawn on the half of a checkerboard that its\n",
   "// translucency pattern has. The composite shader mixes it with its neighbours, which have\n",
   "// what is behind it. All alphas are halved: up to 126 of 255 is a translucent pixel's, 127 is\n",
   "// opaque, and from 128 on is that of the fog behind everything. With anti-aliased edges that\n",
   "// is up to 191, and from 192 on are opaque pixels less than one from an edge.\n",
   "// The nearest edge of the polygon, within a pixel along x (a steep one) or y (a shallow one)\n",
   "float	nearest = 1.0;\n",
   "bool	nearestX;\n",
   "\n",
   "// @at: a linear function that is 0 on the edge, and its slope from one pixel to the next\n",
   "void NearEdge(float at, vec2 slope)\n",
   "{\n",
   "	bool x		= abs(slope.x) >= abs(slope.y);\n",
   "	float along	= x ? slope.x : slope.y;\n",
   "	float off	= abs(along) > 1e-20 ? -at / along : 1.0;\n",
   "	if(abs(off) < abs(nearest)) {\n",
   "		nearest		= off;\n",
   "		nearestX	= x;\n",
   "	}\n",
   "}\n",
   "\n",
   "bool IsOtherHalf()\n",
   "{\n",
   "	return ((int(gl_FragCoord.x) + int(gl_FragCoord.y)) & 1) != (transLayer ? 1 : 0);\n",
   "}\n",
   "\n",
   "// Whether a translucent pixel is on the half its polygon does not have, before the texture and\n",
   "// the light are known. Highlights can make one opaque.\n",
   "bool IsLeftOut(float alpha)\n",
   "{\n",
   "	return alpha < 0.999 && !specularEnabled && IsOtherHalf();\n",
   "}\n",
   "\n",
   "void WriteOutputs(vec4 colour)\n",
   "{\n",
   "	float code = min(colour.a, 1.0) * 127.0;\n",
   "	if(colour.a < 0.999) {\n",
   "		if(specularEnabled && IsOtherHalf()) {\n",
   "			discard;\n",
   "		}\n",
   "	}\n",
   "	else if(edgeAA && abs(nearest) < 1.0) {\n",
   "		// which way, which side and how far in 16 steps\n",
   "		code = 192.0 + (nearestX ? 32.0 : 0.0) + (nearest > 0.0 ? 16.0 : 0.0) + floor(abs(nearest) * 16.0);\n",
   "	}\n",
   "	out0 = vec4(colour.rgb, code / 255.0);\n",
   "}\n",
};

#if !defined(ANDROID) && !defined(CORE_GLES)
/* The scene, with quads as such. There are no geometry shaders in ES 3.0. */
static const char *const quad_vertex_shader[] = {
   GLSL_VERSION_R3D,
   "\n",
   "\n",
   "\n",
   "// uniforms\n",
   "uniform float	modelScale;\n",
   "uniform float	nodeAlpha;\n",
   "uniform float	cota;\n",
   "uniform mat4	modelMat;\n",
   "uniform mat4	projMat;\n",
   "uniform bool	translatorMap;\n",
   "\n",
   "// attributes\n",
   "in vec4		inVertex;\n",
   "in vec3		inNormal;\n",
   "in vec2		inTexCoord;\n",
   "in vec3		inFaceNormal;		// used to emulate r3d culling \n",
   "in float	inFixedShade;\n",
   "in vec4		inColour;\n",
   "in float	inTextureNP;\n",
   "\n",
   "// outputs to geometry shader\n",
   "\n",
   "out VS_OUT\n",
   "{\n",
   "	vec3	viewVertex;\n",
   "	vec3	viewNormal;		// per vertex normal vector\n",
   "	vec2	texCoord;\n",
   "	vec4	color;\n",
   "	float	fixedShade;\n",
   "	float	discardPoly;	// can't have varying bool (glsl spec)\n",
   "	float	LODBase;\n",
   "} vs_out;\n",
   "\n",
   "vec4 GetColour(vec4 colour)\n",
   "{\n",
   "	vec4 c = colour;\n",
   "\n",
   "	if(translatorMap) {\n",
   "		c.rgb *= 16.0;\n",
   "	}\n",
   "\n",
   "	c.a *= nodeAlpha;\n",
   "\n",
   "	return c;\n",
   "}\n",
   "\n",
   "float CalcBackFace(in vec3 viewVertex)\n",
   "{\n",
   "	vec3 vt = viewVertex; // - vec3(0.0);\n",
   "	vec3 vn = mat3(modelMat) * inFaceNormal;\n",
   "\n",
   "	// dot product of face normal with view direction\n",
   "	return dot(vt, vn);\n",
   "}\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "	vs_out.viewVertex	= (modelMat * inVertex).xyz;\n",
   "	vs_out.viewNormal	= (mat3(modelMat) / modelScale) * inNormal;\n",
   "	vs_out.discardPoly	= CalcBackFace(vs_out.viewVertex);\n",
   "	vs_out.color		= GetColour(inColour);\n",
   "	vs_out.texCoord		= inTexCoord;\n",
   "	vs_out.fixedShade	= inFixedShade;\n",
   "	vs_out.LODBase		= vs_out.discardPoly * -cota * inTextureNP;\n",
   "	gl_Position			= (projMat * modelMat) * inVertex;\n",
   "}\n",
};

static const char *const quad_geometry_shader[] = {
   GLSL_VERSION_R3D,
   "\n",
   "\n",
   "\n",
   "layout (lines_adjacency) in;\n",
   "layout (triangle_strip, max_vertices = 4) out;\n",
   "\n",
   "in VS_OUT\n",
   "{\n",
   "	vec3	viewVertex;\n",
   "	vec3	viewNormal;		// per vertex normal vector\n",
   "	vec2	texCoord;\n",
   "	vec4	color;\n",
   "	float	fixedShade;\n",
   "	float	discardPoly;	// can't have varying bool (glsl spec)\n",
   "	float	LODBase;\n",
   "} gs_in[4];\n",
   "\n",
   "out GS_OUT\n",
   "{\n",
   "	vec2 v[4];					// these two are times w, for which they are linear however a polygon is clipped\n",
   "	float area[4];\n",
   "	flat float oneOverW[4];\n",
   "\n",
   "	//our regular attributes\n",
   "	flat vec3	viewVertex[4];\n",
   "	flat vec3	viewNormal[4];		// per vertex normal vector\n",
   "	flat vec2	texCoord[4];\n",
   "	flat vec4	color;\n",
   "	flat float	fixedShade[4];\n",
   "	flat float	LODBase;\n",
   "	vec4 barycentricCoords;			// w = 1: triangle (see main)\n",
   "} gs_out;\n",
   "\n",
   "#ifdef EARLY_DEPTH\n",
   "uniform mat4	projMat;\n",
   "uniform float	layerDepthBias;\n",
   "\n",
   "// What the rasterizer gets as the reverse z of a corner: such that it has more than the fragment\n",
   "// shader's everywhere, and by as little as possible. Between the surface through four corners and\n",
   "// the two triangles there is at most the distance of a triangle to the fourth corner, and never more\n",
   "// than between the corners. @z: theirs. @areas: twice those of the triangles 012, 023, 013, 123.\n",
   "float DepthBound(vec4 z, vec4 areas, int corner)\n",
   "{\n",
   "	float most	= max(max(z.x, z.y), max(z.z, z.w));\n",
   "	float least	= min(min(z.x, z.y), min(z.z, z.w));\n",
   "	float apart	= abs(areas.w * z.x - areas.y * z.y + areas.z * z.z - areas.x * z.w) / max(min(abs(areas.x), abs(areas.y)), 1e-30);\n",
   "	float more	= min(apart, most - least) + most * (1.0 / 16384.0);\n",
   "\n",
   "	// a corner behind the near plane, or a surface that reaches out of its corners as the\n",
   "	// outline is not convex: the nearest there is, for all of it\n",
   "	if (!(least > 0.0 && (most + more) * (1.0 + 1.0 / 512.0) < 1.0) || areas.x * areas.y < 0.0 || areas.z * areas.w < 0.0) {\n",
   "		return 1.0;\n",
   "	}\n",
   "	return (z[corner] + more) * layerDepthBias;\n",
   "}\n",
   "#endif\n",
   "\n",
   "//a*b - c*d, computed in a stable fashion (Kahan)\n",
   "float DifferenceOfProducts(float a, float b, float c, float d)\n",
   "{\n",
   "    precise float cd = c * d;\n",
   "    precise float err = fma(-c, d, cd);\n",
   "    precise float dop = fma(a, b, -cd);\n",
   "    return dop + err;\n",
   "}\n",
   "\n",
   "// writes vertex i's attributes, returns its projected position\n",
   "vec2 SetVertexAttribs(int i)\n",
   "{\n",
   "	float oneOverW			= 1.0 / gl_in[i].gl_Position.w;\n",
   "	gs_out.oneOverW[i]		= oneOverW;\n",
   "\n",
   "	// our regular vertex attribs\n",
   "	gs_out.viewVertex[i]	= gs_in[i].viewVertex * oneOverW;\n",
   "	gs_out.viewNormal[i]	= gs_in[i].viewNormal * oneOverW;\n",
   "	gs_out.texCoord[i]		= gs_in[i].texCoord   * oneOverW;\n",
   "	gs_out.fixedShade[i]	= gs_in[i].fixedShade * oneOverW;\n",
   "\n",
   "	return gl_in[i].gl_Position.xy * oneOverW;\n",
   "}\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "	if(gs_in[0].discardPoly > 0.0) {\n",
   "		return;					//emulate back face culling here (all vertices in poly have same value)\n",
   "	}\n",
   "\n",
   "	// Triangles: stored as quads with vertex 3 being a copy of vertex 2 (CNew3D::CopyVertexData), and the same transform makes both\n",
   "	// positions bit-identical (not spec guaranteed though). The quad code can't handle a duplicate vertex, so emit just 0-2, flagged\n",
   "	// (barycentricCoords.w) for the fragment shader's barycentric path, which is exact for it. Slot 3 must still be set\n",
   "	// below: the fragment shader reads its oneOverW in the coplanar depth test, and the rest with weight 0.\n",
   "	bool triangle = (gl_in[3].gl_Position == gl_in[2].gl_Position);\n",
   "\n",
   "	// flat attributes\n",
   "	gs_out.color = gs_in[0].color;\n",
   "	gs_out.LODBase = gs_in[0].LODBase;\n",
   "\n",
   "#ifdef EARLY_DEPTH\n",
   "	vec4 z = projMat[3][2] / vec4(gl_in[0].gl_Position.w, gl_in[1].gl_Position.w, gl_in[2].gl_Position.w, gl_in[3].gl_Position.w);\n",
   "#endif\n",
   "\n",
   "	if (triangle) {\n",
   "		vec2 at[4];\n",
   "		for (int i=0; i<4; i++) {\n",
   "			at[i] = SetVertexAttribs(i);\n",
   "		}\n",
   "		for (int i=0; i<3; i++) {\n",
   "			for (int j=0; j<4; j++) {\n",
   "				gs_out.v[j] = at[j] * gl_in[i].gl_Position.w - gl_in[i].gl_Position.xy;\n",
   "			}\n",
   "			gs_out.barycentricCoords = vec4(i==0, i==1, i==2, 1.0);\n",
   "			gl_Position = gl_in[i].gl_Position;\n",
   "#ifdef EARLY_DEPTH\n",
   "			gl_Position.z = DepthBound(z, vec4(0.0), i) * gl_Position.w;\n",
   "#endif\n",
   "			EmitVertex();\n",
   "		}\n",
   "		return;\n",
   "	}\n",
   "\n",
   "	vec2 v[4];\n",
   "\n",
   "	for (int i=0; i<4; i++) {\n",
   "		v[i] = SetVertexAttribs(i);\n",
   "	}\n",
   "\n",
   "	// precompute crossproducts for all vertex combinations to be looked up in loop below for area computation\n",
   "	// (cross[i*4+j] for vertices i and j; a flat array because arrays of arrays would need GLSL 4.30)\n",
   "	precise float cross[16];\n",
   "	for (int i=0; i<4; i++)\n",
   "	{\n",
   "		cross[i*4+i] = 0.0;\n",
   "		for (int j=0; j<4; j++)			// not from i+1 on: Mesa's llvmpipe then reads vertices there are none of\n",
   "			if (j > i) cross[i*4+j] = DifferenceOfProducts(gl_in[i].gl_Position.x, gl_in[j].gl_Position.y, gl_in[j].gl_Position.x, gl_in[i].gl_Position.y) / (gl_in[i].gl_Position.w * gl_in[j].gl_Position.w);\n",
   "	}\n",
   "	for (int i=1; i<4; i++)\n",
   "		for (int j=0; j<i; j++)\n",
   "			cross[i*4+j] = -cross[j*4+i];\n",
   "#ifdef EARLY_DEPTH\n",
   "	vec4 areas = vec4(cross[1] + cross[6] + cross[8], cross[2] + cross[11] + cross[12],\n",
   "		cross[1] + cross[7] + cross[12], cross[6] + cross[11] + cross[13]);\n",
   "#endif\n",
   "\n",
   "	for (int i=0; i<4; i++) {\n",
   "		// Mapping of polygon vertex order to triangle strip vertex order.\n",
   "		//\n",
   "		// Quad (lines adjacency)    Triangle strip\n",
   "		// vertex order:             vertex order:\n",
   "		// \n",
   "		//        1----2                 0----2\n",
   "		//        |    |      ===>       |  / |\n",
   "		//        |    |                 | /  |\n",
   "		//        0----3                 1----3\n",
   "		//\n",
   "		const int reorder[4] = int[4]( 1, 0, 2, 3 );\n",
   "		int ii = reorder[i];\n",
   "\n",
   "		for (int j=0; j<4; j++) {\n",
   "			gs_out.v[j] = v[j] * gl_in[ii].gl_Position.w - gl_in[ii].gl_Position.xy;\n",
   "			int j_next = (j+1) % 4;\n",
   "			// compute area via shoelace algorithm BUT divided by w afterwards to improve precision!\n",
   "			// in addition also use Kahans algorithm to further improve precision of the 2D crossproducts\n",
   "			gs_out.area[j] = (cross[j*4+j_next] + cross[j_next*4+ii] + cross[ii*4+j]) * gl_in[ii].gl_Position.w;\n",
   "		}\n",
   "\n",
   "		const vec3 bary[4] = vec3[](\n",
   "			vec3(1.0, 0.0, 0.0),\n",
   "			vec3(0.0, 1.0, 0.0),\n",
   "			vec3(0.0, 0.0, 1.0),\n",
   "			vec3(0.0,-1.0, 0.0)		// make the last coordinate negative so we can tell the difference between the triangles\n",
   "		);\n",
   "\n",
   "		gs_out.barycentricCoords = vec4(bary[ii], 0.0);\n",
   "\n",
   "		gl_Position = gl_in[ii].gl_Position;\n",
   "#ifdef EARLY_DEPTH\n",
   "		gl_Position.z = DepthBound(z, areas, ii) * gl_Position.w;\n",
   "#endif\n",
   "\n",
   "		EmitVertex();\n",
   "	}\n",
   "}\n",
   "\n",
};

static const char *const quad_fragment_shader[] = {
   GLSL_VERSION_R3D,
   "\n",
   "\n",
   "\n",
   "uniform usampler2D textureBank[2];			// entire texture sheet\n",
   "\n",
   "// texturing\n",
   "uniform bool	textureEnabled;\n",
   "uniform bool	microTexture;\n",
   "uniform float	microTextureMinLOD;\n",
   "uniform int		microTextureID;\n",
   "uniform ivec4	baseTexInfo;		// x/y are x,y positions in the texture sheet. z/w are with and height\n",
   "uniform int		baseTexType;\n",
   "uniform bool	textureInverted;\n",
   "uniform bool	textureAlpha;\n",
   "uniform bool	alphaTest;\n",
   "uniform bool	transEdge;			// edge on translucency: the edge of a contour texture keeps its alpha\n",
   "uniform bool	transLayer;			// the translucency pattern of the polygon\n",
   "uniform ivec2	textureWrapMode;\n",
   "uniform int		texturePage;\n",
   "\n",
   "// general\n",
   "uniform vec3	fogColour;\n",
   "uniform vec4	spotEllipse;		// spotlight ellipse position: .x=X position (screen coordinates), .y=Y position, .z=half-width, .w=half-height)\n",
   "uniform vec2	spotRange;			// spotlight Z range: .x=start (viewspace coordinates), .y=limit\n",
   "uniform vec3	spotColor;			// spotlight RGB color\n",
   "uniform vec3	spotFogColor;		// spotlight RGB color on fog\n",
   "uniform vec3	lighting[2];		// lighting state (lighting[0] = sun direction, lighting[1].x,y = diffuse, ambient intensities from 0-1.0)\n",
   "uniform bool	lightEnabled;		// lighting enabled (1.0) or luminous (0.0), drawn at full intensity\n",
   "uniform bool	sunClamp;			// not used by daytona and la machine guns\n",
   "uniform bool	intensityClamp;		// some games such as daytona and \n",
   "uniform bool	specularEnabled;	// specular enabled\n",
   "uniform float	specularValue;		// specular coefficient\n",
   "uniform float	shininess;			// specular shininess\n",
   "uniform float	fogIntensity;\n",
   "uniform float	fogDensity;\n",
   "uniform float	fogStart;\n",
   "uniform float	fogAttenuation;\n",
   "uniform float	fogAmbient;\n",
   "uniform bool	fixedShading;\n",
   "uniform bool	smoothShading;\n",
   "uniform highp float	layerDepthBias;		// PRO-1000: >1.0 pulls layered polys towards the viewer (reverse z)\n",
   "uniform bool	step15Luminous;\n",
   "uniform bool	edgeAA;\n",
   "\n",
   "// matrices (shared with vertex shader)\n",
   "uniform mat4	projMat;\n",
   "\n",
   "//interpolated inputs from geometry shader\n",
   "\n",
   "in GS_OUT\n",
   "{\n",
   "	vec2 v[4];					// these two are times w, for which they are linear however a polygon is clipped\n",
   "	float area[4];\n",
   "	flat float oneOverW[4];\n",
   "\n",
   "	//our regular attributes\n",
   "	flat vec3	viewVertex[4];\n",
   "	flat vec3	viewNormal[4];		// per vertex normal vector\n",
   "	flat vec2	texCoord[4];\n",
   "	flat vec4	color;\n",
   "	flat float	fixedShade[4];\n",
   "	flat float	LODBase;\n",
   "	vec4 barycentricCoords;\n",
   "} fs_in;\n",
   "\n",
   "//our calculated vertex attributes from the above\n",
   "vec3	fsViewVertex;\n",
   "vec3	fsViewNormal;\n",
   "vec2	fsTexCoord;\n",
   "vec4	fsColor;\n",
   "float	fsFixedShade;\n",
   "float	fsLODBase;\n",
   "\n",
   "#ifdef EARLY_DEPTH\n",
   "// The geometry shader has the rasterizer give more than what is written here, so that hidden\n",
   "// fragments can be dropped before they are shaded\n",
   "layout(depth_less) out float gl_FragDepth;\n",
   "#endif\n",
   "\n",
   "//outputs\n",
   "layout(location = 0) out vec4 out0;\n",
   "\n",
   "// forward declarations (see common file)\n",
   "\n",
   "float CalcFog();\n",
   "void Step15Luminous(inout vec4 colour);\n",
   "vec4 GetTextureValue();\n",
   "void WriteOutputs(vec4 colour);\n",
   "bool IsLeftOut(float alpha);\n",
   "void NearEdge(float at, vec2 slope);\n",
   "float Sqr(float a);\n",
   "float SqrLength(vec2 a);\n",
   "void ComputeSpotlight(vec4 spotEllipse, vec2 spotRange, float viewZ, out float lobeEffect, out float lobeFogEffect);\n",
   "\n",
   "void QuadraticInterpolation(vec2 v[4])\n",
   "{\n",
   "	// init interpolated vertex attributes\n",
   "	fsViewVertex	= vec3(0.0);\n",
   "	fsViewNormal	= vec3(0.0);\n",
   "	fsTexCoord		= vec2(0.0);\n",
   "	fsFixedShade	= 0.0;\n",
   "\n",
   "	float interp_oneOverW	= 0.0;\n",
   "	float uSum				= 0.0;\n",
   "\n",
   "	const float hpFMin		= 0.00006103515625;		// half precision FLT_MIN\n",
   "	bool extreme_edge		= (fs_in.barycentricCoords.w > 0.5 || fs_in.barycentricCoords.x <= hpFMin || fs_in.barycentricCoords.z <= hpFMin); // w: triangle\n",
   "\n",
   "	// As the coordinates get closer to the poly edge the interpolated areas can approach zero which can blow up the maths leading to bad interpolation.\n",
   "	// In this case we fall back to 3 point triangle interpolation (really 2 because 1 coord will be zero).\n",
   "	// This code will only get triggered in rarer corner cases\n",
   "\n",
   "	float u[4];\n",
   "	if(extreme_edge)\n",
   "	{\n",
   "		for (int i=0; i<4; i++) {\n",
   "			int b = (i == 3) ? 1  // 2nd triangle\n",
   "			                 : i; // 1st triangle\n",
   "			float baryCoord	= abs(fs_in.barycentricCoords[b]);\n",
   "			u[i] = baryCoord / fs_in.oneOverW[i];\n",
   "			if((i == 1 && !(fs_in.barycentricCoords.y>0.0)) // ignore u[1] if 2nd triangle\n",
   "			 ||(i == 3 &&  (fs_in.barycentricCoords.y>0.0)) // ignore u[3] if 1st triangle\n",
   "			 ||(baryCoord <= hpFMin))\n",
   "			{\n",
   "				u[i] = 0.0;\n",
   "			}\n",
   "		}\n",
   "	}\n",
   "	else\n",
   "	{\n",
   "		for (int i=0; i<4; i++)\n",
   "			u[i] = length(v[i]) * sign(fs_in.oneOverW[i]); // is w[i] negative?\n",
   "\n",
   "		precise float t[4];\n",
   "		for (int i=0; i<4; i++) {\n",
   "			int i_next = (i+1)%4;\n",
   "			float area = fs_in.area[i] * gl_FragCoord.w;\n",
   "			if(area==0.0) t[i] = 0.0; // check for zero area to avoid div by zero\n",
   "			else                   t[i] = fma(u[i],u[i_next], -dot(v[i],v[i_next])) / area;\n",
   "		}\n",
   "\n",
   "		int lambdaSignCount = 0; // to discard fragments if all the weights are neither all negative nor all positive (=outside the convex/concave/crossed quad).\n",
   "\n",
   "		for (uint i=0; i<4; i++) {\n",
   "			uint i_prev = (i-1)%4;\n",
   "			u[i] = (t[i_prev] + t[i]) / u[i];\n",
   "			lambdaSignCount += (t[i_prev] < -t[i]) ? -1 : 1;\n",
   "		}\n",
   "\n",
   "		if (lambdaSignCount == 0) { // one can either check for == 0 or abs(...) != 4, both should(!) be equivalent (but in practice its not due to precision issues, but these cases are extremely rare)\n",
   "			discard;	// fine for helper invocations too: nothing here uses derivatives (textures are read with texelFetch)\n",
   "		}\n",
   "\n",
   "		for (int i=0; i<4; i++) {\n",
   "			interp_oneOverW	= fma(fs_in.oneOverW[i], u[i], interp_oneOverW);\n",
   "			uSum           += u[i];\n",
   "		}\n",
   "	}\n",
   "\n",
   "	// shared computations\n",
   "	for (int i=0; i<4; i++) {\n",
   "		fsViewVertex	= fma(fs_in.viewVertex[i], vec3(u[i]), fsViewVertex);\n",
   "		fsViewNormal	= fma(fs_in.viewNormal[i], vec3(u[i]), fsViewNormal);\n",
   "		fsTexCoord		= fma(fs_in.texCoord[i], vec2(u[i]), fsTexCoord);\n",
   "		fsFixedShade	= fma(fs_in.fixedShade[i], u[i], fsFixedShade);\n",
   "	}\n",
   "\n",
   "	// finalize the 2 cases\n",
   "	if(extreme_edge)\n",
   "	{\n",
   "		float w = (projMat * vec4(fsViewVertex,1.0)).w;\n",
   "\n",
   "		interp_oneOverW = 1.0 / w;\n",
   "		uSum = 1.0;\n",
   "	}\n",
   "	else\n",
   "	{\n",
   "		float inv = 1.0/interp_oneOverW;\n",
   "		fsViewVertex *= inv;\n",
   "		fsViewNormal *= inv;\n",
   "		fsTexCoord   *= inv;\n",
   "		fsFixedShade *= inv;\n",
   "	}\n",
   "\n",
   "	vec4 vertex;\n",
   "	float depth;\n",
   "\n",
   "	// dirty hack for co-planar polys that really need 100% identical values to depth test correctly\n",
   "	// the reason we waste cycles and calculate depth value here is because we have run out of vertex attribs\n",
   "	if(fs_in.oneOverW[0]==fs_in.oneOverW[1] && \n",
   "	   fs_in.oneOverW[1]==fs_in.oneOverW[2] && \n",
   "	   fs_in.oneOverW[2]==fs_in.oneOverW[3]) {\n",
   "\n",
   "		fsViewVertex.z	= fs_in.viewVertex[0].z / fs_in.oneOverW[0];\n",
   "		vertex			= projMat * vec4(fsViewVertex,1.0);\n",
   "		depth			= vertex.z / vertex.w;\n",
   "	}\n",
   "	else {\n",
   "		vertex.z		= projMat[2][2] * fsViewVertex.z + projMat[3][2];		// standard projMat * vertex - but just using Z components\n",
   "		depth			= vertex.z * (interp_oneOverW/uSum);\n",
   "	}\n",
   "\n",
   "	fsColor			= fs_in.color;\n",
   "	fsLODBase		= fs_in.LODBase;\n",
   "\n",
   "#ifdef EARLY_DEPTH\n",
   "	if (depth > 1.00001) {\n",
   "		discard;		// before the near plane, where the geometry shader does not clip\n",
   "	}\n",
   "	gl_FragDepth = min(depth * layerDepthBias, gl_FragCoord.z);	// on slivers it is not as exact as the rasterizer\n",
   "#else\n",
   "	gl_FragDepth = depth * layerDepthBias;\n",
   "#endif\n",
   "}\n",
   "\n",
   "void main()\n",
   "{\n",
   "	vec4 tex1Data;\n",
   "	vec4 colData;\n",
   "	vec4 finalData;\n",
   "	vec4 fogData;\n",
   "\n",
   "	vec2 v[4];					// the corners, relative to the fragment\n",
   "	for(int i=0; i<4; i++) {\n",
   "		v[i] = fs_in.v[i] * gl_FragCoord.w;\n",
   "	}\n",
   "	if(edgeAA) {\n",
   "		// the corners are relative to the fragment: how far they move from one to the next is a pixel\n",
   "		vec2 pixel = vec2(dFdx(v[0].x), dFdy(v[0].y));\n",
   "		for(int i=0; i<4; i++) {\n",
   "			vec2 a = v[i] / pixel;\n",
   "			vec2 e = v[(i+1)%4] / pixel - a;\n",
   "			NearEdge(a.x * e.y - a.y * e.x, vec2(e.y, -e.x));\n",
   "		}\n",
   "	}\n",
   "\n",
   "	if(IsLeftOut(fs_in.color.a)) {\n",
   "		discard;\n",
   "	}\n",
   "\n",
   "	QuadraticInterpolation(v);	// calculate our vertex attributes\n",
   "\n",
   "	fogData = vec4(fogColour.rgb * fogAmbient, CalcFog());\n",
   "	tex1Data = vec4(1.0, 1.0, 1.0, 1.0);\n",
   "\n",
   "	if(textureEnabled) {\n",
   "		tex1Data = GetTextureValue();\n",
   "	}\n",
   "\n",
   "	colData = fsColor;\n",
   "	Step15Luminous(colData);			// no-op for step 2.0+\n",
   "	finalData = tex1Data * colData;\n",
   "\n",
   "	if (finalData.a < (1.0/32.0) || IsLeftOut(finalData.a)) {		// basically chuck out any totally transparent pixels value = 1/16 the smallest transparency level h/w supports\n",
   "		discard;\n",
   "	}\n",
   "\n",
   "	float lobeEffect;\n",
   "	float lobeFogEffect;\n",
   "	ComputeSpotlight(spotEllipse, spotRange, fsViewVertex.z, lobeEffect, lobeFogEffect);\n",
   "\n",
   "	if (lightEnabled) {\n",
   "		vec3   lightIntensity;\n",
   "		vec3   sunVector;     // sun lighting vector (as reflecting away from vertex)\n",
   "		float  sunFactor;     // sun light projection along vertex normal (0.0 to 1.0)\n",
   "\n",
   "		// Sun angle\n",
   "		sunVector = lighting[0];\n",
   "\n",
   "		// Compute diffuse factor for sunlight\n",
   "		if(fixedShading) {\n",
   "			sunFactor = fsFixedShade;\n",
   "		}\n",
   "		else {\n",
   "			sunFactor = dot(sunVector, fsViewNormal);\n",
   "		}\n",
   "\n",
   "		// Clamp ceil, fix for upscaled models without \"modelScale\" defined\n",
   "		sunFactor = clamp(sunFactor,-1.0,1.0);\n",
   "\n",
   "		// Optional clamping, value is allowed to be negative\n",
   "		// We suspect that translucent polygons are always clamped (e.g. lasers in Daytona 2)\n",
   "		if(sunClamp || finalData.a<0.999) {\n",
   "			sunFactor = max(sunFactor,0.0);\n",
   "		}\n",
   "\n",
   "		// Total light intensity: sum of all components \n",
   "		lightIntensity = vec3(sunFactor*lighting[1].x + lighting[1].y);   // diffuse + ambient\n",
   "\n",
   "		lightIntensity += spotColor*lobeEffect;\n",
   "\n",
   "		// Upper clamp is optional, step 1.5+ games will drive brightness beyond 100%\n",
   "		if(intensityClamp) {\n",
   "			lightIntensity = min(lightIntensity,1.0);\n",
   "		}\n",
   "\n",
   "		finalData.rgb *= lightIntensity;\n",
   "\n",
   "		// for now assume fixed shading doesn't work with specular\n",
   "		if (specularEnabled) {\n",
   "\n",
   "			float specularFactor;\n",
   "\n",
   "			if (smoothShading)\n",
   "			{\n",
   "				// Always clamp floor to zero\n",
   "				float NdotL = max(0.0, sunFactor);\n",
   "\n",
   "				const float expIndex[4]  = float[4](8.0, 16.0, 32.0, 64.0);\n",
   "				const float multIndex[4] = float[4](1.6, 1.6, 2.4, 3.2);\n",
   "				float exponent = expIndex[int(shininess)];\n",
   "\n",
   "				specularFactor = pow(NdotL, exponent);\n",
   "				specularFactor *= multIndex[int(shininess)];\n",
   "			}\n",
   "			else\n",
   "			{\n",
   "				// flat shaded polys use Phong reflection model (R dot V) without any exponent or multiplier\n",
   "				// V = (0.0, 0.0, 1.0) is used by Model 3 as a fast approximation, so R dot V = R.z\n",
   "				vec3 R = reflect(-sunVector, fsViewNormal);\n",
   "				specularFactor = max(0.0, R.z);\n",
   "			}\n",
   "\n",
   "			specularFactor *= specularValue;\n",
   "			specularFactor *= lighting[1].x;\n",
   "\n",
   "			if (colData.a < 1.0) {\n",
   "				/// Specular hi-light affects translucent polygons alpha channel ///\n",
   "				finalData.a = max(finalData.a, specularFactor);\n",
   "			}\n",
   "\n",
   "			finalData.rgb += specularFactor;\n",
   "		}\n",
   "	}\n",
   "\n",
   "	// Final clamp: we need it for proper shading in dimmed light and dark ambients\n",
   "	finalData.rgb = min(finalData.rgb, vec3(1.0));\n",
   "\n",
   "	// Spotlight on fog\n",
   "	vec3 lSpotFogColor = spotFogColor * fogAttenuation * fogColour.rgb * lobeFogEffect;\n",
   "\n",
   "	// Fog & spotlight applied\n",
   "	finalData.rgb = mix(finalData.rgb, fogData.rgb + lSpotFogColor, fogData.a);\n",
   "\n",
   "	// Write outputs to colour buffers\n",
   "	WriteOutputs(finalData);\n",
   "}\n",
};
#endif

/* Covers the viewport */
static const char *const cover_vertex_shader[] = {
   GLSL_VERSION_3D,
   "\n",
   "\n",
   "void main(void)\n",
   "{\n",
   "	const vec4 vertices[] = vec4[](vec4(-1.0, -1.0, 0.0, 1.0),\n",
   "									vec4(-1.0,  1.0, 0.0, 1.0),\n",
   "									vec4( 1.0, -1.0, 0.0, 1.0),\n",
   "									vec4( 1.0,  1.0, 0.0, 1.0));\n",
   "\n",
   "	gl_Position = vertices[gl_VertexID % 4];\n",
   "}\n",
   "\n",
};

static const char *const composite_fragment_shader[] = {
   GLSL_VERSION_3D,
   "\n",
   "// Translucent pixels are drawn on half of a checkerboard, and their alpha says which they are\n",
   "// (WriteOutputs()). Of such a pixel the four neighbours are on the other half:\n",
   "//   - it goes over their average, which is what is behind it,\n",
   "//   - but if some are translucent too the other pattern overlaps, and the two are mixed: opaque.\n",
   "//   - What is not translucent and has two or more translucent neighbours is behind them. With\n",
   "//     only one it is beside them.\n",
   "// With edgeAA a polygon covers a pixel that its edge crosses as far as it reaches into it, as with the\n",
   "// Real3D: its own pixels let their neighbour through, and it reaches into those that are not its own.\n",
   "// There is none of that next to what is translucent, or at the borders.\n",
   "uniform sampler2D tex0;\n",
   "uniform bool edgeAA;\n",
   "\n",
   "out vec4 fragColor;\n",
   "\n",
   "// What is not translucent, premultiplied\n",
   "vec4 Solid(vec4 c)\n",
   "{\n",
   "	float a = c.a * 255.0 - 128.0;\n",
   "	if(edgeAA) {\n",
   "		a = a > 63.5 ? 1.0 : a / 63.0;\n",
   "	}\n",
   "	else {\n",
   "		a /= 127.0;\n",
   "	}\n",
   "	a = c.a < 0.5 ? 1.0 : a;\n",
   "	return vec4(c.rgb * a, a);\n",
   "}\n",
   "\n",
   "// The neighbour an edge is towards, and how far it is\n",
   "ivec2 Edge(float alpha, out float far)\n",
   "{\n",
   "	int code	= int(alpha * 255.0 + 0.5) - 192;\n",
   "	int side	= (code & 16) != 0 ? 1 : -1;\n",
   "	far			= (float(code & 15) + 0.5) / 16.0;\n",
   "	if(code < 0) {\n",
   "		return ivec2(0);\n",
   "	}\n",
   "	return (code & 32) != 0 ? ivec2(side, 0) : ivec2(0, side);\n",
   "}\n",
   "\n",
   "void main()\n",
   "{\n",
   "	const ivec2 offsets[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));\n",
   "	ivec2 p		= ivec2(gl_FragCoord.xy);\n",
   "	ivec2 last	= textureSize(tex0, 0) - 1;\n",
   "	vec4 centre	= texelFetch(tex0, p, 0);\n",
   "	bool marked	= centre.a < 0.496;\n",
   "	vec4 there	= vec4(0.0);		// the sum of the translucent neighbours,\n",
   "	vec4 behind	= vec4(0.0);		// and that of the others, premultiplied\n",
   "	float num	= 0.0;\n",
   "	vec4 front;\n",
   "	vec4 next[4];\n",
   "	int i;\n",
   "\n",
   "	for(i=0; i<4; i++) {\n",
   "		// at the borders there is the one opposite, which is on the same half\n",
   "		next[i]		= texelFetch(tex0, last - abs(last - abs(p + offsets[i])), 0);\n",
   "		if(next[i].a < 0.496) {\n",
   "			there	+= vec4(next[i].rgb, next[i].a * (255.0/127.0));\n",
   "			num		+= 1.0;\n",
   "		}\n",
   "		else {\n",
   "			behind	+= Solid(next[i]);\n",
   "		}\n",
   "	}\n",
   "\n",
   "	front	= num > 0.0 ? there / num : vec4(0.0);\n",
   "	if(marked) {\n",
   "		centre.a *= 255.0/127.0;\n",
   "		if(num > 0.0) {\n",
   "			fragColor	= vec4(mix(front.rgb, centre.rgb, (centre.a + (1.0 - front.a)) / 2.0), 1.0);\n",
   "			return;\n",
   "		}\n",
   "		front	= centre;\n",
   "		behind	*= 0.25;\n",
   "	}\n",
   "	else {\n",
   "		behind	= Solid(centre);\n",
   "		if(num < 1.5) {\n",
   "			front = vec4(0.0);\n",
   "		}\n",
   "		if(edgeAA && num < 0.5 && p.x > 0 && p.y > 0 && p.x < last.x && p.y < last.y) {\n",
   "			// the pixels on the diagonals are on the same half\n",
   "			float least = min(min(texelFetch(tex0, p + ivec2(-1, -1), 0).a, texelFetch(tex0, p + ivec2(1, 1), 0).a),\n",
   "				min(texelFetch(tex0, p + ivec2(-1, 1), 0).a, texelFetch(tex0, p + ivec2(1, -1), 0).a));\n",
   "			if(least > 0.496) {\n",
   "				float far, reach;\n",
   "				ivec2 to	= Edge(centre.a, far);\n",
   "				vec4 mixed	= behind;\n",
   "				for(i=0; i<4; i++) {\n",
   "					if(far < 0.5 && to == offsets[i]) {\n",
   "						mixed = mix(mixed, Solid(next[i]), 0.5 - far);\n",
   "					}\n",
   "				}\n",
   "				for(i=0; i<4; i++) {\n",
   "					if(Edge(next[i].a, reach) == -offsets[i] && reach > 0.5) {\n",
   "						mixed = mix(mixed, Solid(next[i]), reach - 0.5);\n",
   "					}\n",
   "				}\n",
   "				behind = mixed;\n",
   "			}\n",
   "		}\n",
   "	}\n",
   "	fragColor = vec4(front.rgb * front.a, front.a) + behind * (1.0 - front.a);	// premultiplied\n",
   "}\n",
};

static const char *const fog_fragment_shader[] = {
   GLSL_VERSION_3D,
   "\n",
   "\n",
   "uniform float	fogAttenuation;\n",
   "uniform float	fogAmbient;\n",
   "uniform vec4	fogColour;\n",
   "uniform vec3	spotFogColor;\n",
   "uniform vec4	spotEllipse;\n",
   "\n",
   "// Spotlight on fog\n",
   "float	ellipse;\n",
   "vec2	position, size;\n",
   "vec3	lSpotFogColor;\n",
   "\n",
   "// Scroll fog\n",
   "float	lfogAttenuation;\n",
   "vec3	lFogColor;\n",
   "vec4	scrollFog;\n",
   "\n",
   "// outputs\n",
   "layout(location = 0) out vec4 out0;\n",
   "\n",
   "void main()\n",
   "{\n",
   "	// Scroll fog base color\n",
   "	lFogColor = fogColour.rgb * fogAmbient;\n",
   "\n",
   "	// Spotlight on fog (area) \n",
   "	position = spotEllipse.xy;\n",
   "	size = spotEllipse.zw;\n",
   "	ellipse = length((gl_FragCoord.xy - position) / size);\n",
   "	ellipse = ellipse * ellipse;			// decay rate = square of distance from center\n",
   "	ellipse = 1.0 - ellipse;				// invert\n",
   "	ellipse = max(0.0, ellipse);			// clamp\n",
   "\n",
   "	// Spotlight on fog (color)\n",
   "	lSpotFogColor = mix(vec3(0.0), spotFogColor * ellipse * fogColour.rgb, fogAttenuation);\n",
   "\n",
   "	// Scroll fog density\n",
   "	scrollFog = vec4(lFogColor + lSpotFogColor, fogColour.a);\n",
   "\n",
   "	// Final Color\n",
   "	out0 = scrollFog;		// its alpha is that of what is not translucent, see WriteOutputs()\n",
   "}\n",
   "\n",
};

/******************************************************************************
 Programs
******************************************************************************/

/* Attaches a shader made of @first, with @define after its first string, which is
 * the version, and then @second to a program */
static bool attach_shader(GLuint program, GLenum type, const char *define, const char *const *first, unsigned first_count,
      const char *const *second, unsigned second_count)
{
   const unsigned count = first_count + second_count + 1;
   const GLchar **source = (const GLchar **)malloc(count * sizeof(*source));
   const GLuint shader = glCreateShader(type);
   GLint compiled = GL_FALSE;

   if (source)
   {
      source[0] = first[0];
      source[1] = define;
      memcpy((void *)(source + 2), first + 1, (first_count - 1) * sizeof(*source));
      if (second_count)
         memcpy((void *)(source + first_count + 1), second, second_count * sizeof(*source));
      glShaderSource(shader, (GLsizei)count, source, NULL);
      glCompileShader(shader);
      free((void *)source);

      glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
      if (!compiled)
      {
         char log[2048];

         log[0] = '\0';
         glGetShaderInfoLog(shader, sizeof(log), NULL, log);
         ErrorLog("New3D: a shader does not compile:\n%s", log);
      }
      glAttachShader(program, shader);
   }
   glDeleteShader(shader);    /* the program keeps it */
   return compiled != GL_FALSE;
}

#if !defined(ANDROID) && !defined(CORE_GLES)
static bool has_extension(const char *name)
{
   GLint count = 0;
   GLint i;

   glGetIntegerv(GL_NUM_EXTENSIONS, &count);
   for (i = 0; i < count; i++)
      if (!strcmp((const char *)glGetStringi(GL_EXTENSIONS, (GLuint)i), name))
         return true;
   return false;
}
#endif

static bool load_mesh_program(new3d_gl_t *gl, bool quads)
{
   /* Without a depth range from 0 to 1 the rasterizer's depth has no precision for a
    * reverse z, and the shaders write it: every fragment is shaded, hidden or not */
   const char *define   = !gl->clip_control ? "" : quads
      ? "#extension GL_ARB_conservative_depth : require\n#define EARLY_DEPTH\n" : "#define EARLY_DEPTH\n";
   const GLuint program = glCreateProgram();
   GLint linked = GL_FALSE;
   bool ok;
   unsigned i;

#if !defined(ANDROID) && !defined(CORE_GLES)
   if (quads)
   {
      ok = attach_shader(program, GL_VERTEX_SHADER, define, quad_vertex_shader, COUNT(quad_vertex_shader), NULL, 0);
      ok = attach_shader(program, GL_GEOMETRY_SHADER, define, quad_geometry_shader, COUNT(quad_geometry_shader), NULL, 0) && ok;
      ok = attach_shader(program, GL_FRAGMENT_SHADER, define, quad_fragment_shader, COUNT(quad_fragment_shader),
            mesh_fragment_common, COUNT(mesh_fragment_common)) && ok;
   }
   else
#endif
   {
      ok = attach_shader(program, GL_VERTEX_SHADER, define, mesh_vertex_shader, COUNT(mesh_vertex_shader), NULL, 0);
      ok = attach_shader(program, GL_FRAGMENT_SHADER, define, mesh_fragment_shader, COUNT(mesh_fragment_shader),
            mesh_fragment_common, COUNT(mesh_fragment_common)) && ok;
   }
   gl->primitive    = quads ? GL_LINES_ADJACENCY : GL_TRIANGLES;
   gl->mesh_program = program;

   glLinkProgram(program);
   glGetProgramiv(program, GL_LINK_STATUS, &linked);
   if (!linked)
   {
      char log[2048];

      log[0] = '\0';
      glGetProgramInfoLog(program, sizeof(log), NULL, log);
      ErrorLog("New3D: the shaders do not link:\n%s", log);
   }

   for (i = 0; i < NUM_MESH_UNIFORMS; i++)
      gl->mesh_loc[i] = glGetUniformLocation(program, mesh_uniform_names[i]);
   return ok && linked;
}

/******************************************************************************
 Texture memory
******************************************************************************/

static GLuint create_bank(void)
{
   GLuint texture;
   int level;

   glGenTextures(1, &texture);
   glBindTexture(GL_TEXTURE_2D, texture);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);

   for (level = 0; level < RHI_BANK_LEVELS; level++)
   {
      const int width  = RHI_BANK_WIDTH >> level;
      const int height = RHI_BANK_HEIGHT >> level;

      glTexImage2D(GL_TEXTURE_2D, level, GL_R16UI, width, height ? height : 1, 0, GL_RED_INTEGER,
            GL_UNSIGNED_SHORT, NULL);
   }
   return texture;
}

void new3d_gl_bank_upload(new3d_gl_t *gl, int bank, int level, const rhi_rect_t *rect, const UINT16 *texels)
{
   /* OpenGL reads the rectangle straight out of the texture RAM */
   glBindTexture(GL_TEXTURE_2D, gl->banks[bank]);
   glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
   glPixelStorei(GL_UNPACK_ROW_LENGTH, RHI_BANK_WIDTH);
   glTexSubImage2D(GL_TEXTURE_2D, level, rect->x, rect->y, rect->width, rect->height, GL_RED_INTEGER,
         GL_UNSIGNED_SHORT, texels);
   glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
}

/******************************************************************************
 Vertices
******************************************************************************/

rhi_vertex_t *new3d_gl_map_vertices(new3d_gl_t *gl, int first, int count)
{
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   /* Unsynchronized, as the GPU reads the other half of the dynamic vertices.
    * Only what new3d_gl_unmap_vertices() is told of gets flushed, so the range
    * can be larger than what is written. */
   return (rhi_vertex_t *)glMapBufferRange(GL_ARRAY_BUFFER, (GLintptr)first * (GLintptr)sizeof(rhi_vertex_t),
         (GLsizeiptr)count * (GLsizeiptr)sizeof(rhi_vertex_t),
         GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT | GL_MAP_FLUSH_EXPLICIT_BIT);
}

void new3d_gl_unmap_vertices(new3d_gl_t *gl, int written)
{
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   if (written > 0)
      glFlushMappedBufferRange(GL_ARRAY_BUFFER, 0, (GLsizeiptr)written * (GLsizeiptr)sizeof(rhi_vertex_t));
   glUnmapBuffer(GL_ARRAY_BUFFER);
}

void new3d_gl_upload_vertices(new3d_gl_t *gl, int first, int count, const rhi_vertex_t *vertices, bool unused)
{
   const GLintptr offset = (GLintptr)first * (GLintptr)sizeof(*vertices);
   const GLsizeiptr size = (GLsizeiptr)count * (GLsizeiptr)sizeof(*vertices);

   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   if (unused)
   {
      void *to = glMapBufferRange(GL_ARRAY_BUFFER, offset, size,
            GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);

      if (to)
      {
         memcpy(to, vertices, (size_t)size);
         glUnmapBuffer(GL_ARRAY_BUFFER);
         return;
      }
   }
   glBufferSubData(GL_ARRAY_BUFFER, offset, size, vertices);
}

static void create_vertices(new3d_gl_t *gl)
{
   unsigned i;

   glGenVertexArrays(1, &gl->empty_vao);
   glGenVertexArrays(1, &gl->vertices_vao);
   glGenBuffers(1, &gl->vertices);
   glBindVertexArray(gl->vertices_vao);
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)NUM_VERTICES * (GLsizeiptr)sizeof(rhi_vertex_t), NULL, GL_DYNAMIC_DRAW);

   for (i = 0; i < COUNT(mesh_attributes); i++)
   {
      const GLint loc = glGetAttribLocation(gl->mesh_program, mesh_attributes[i].name);

      if (loc < 0)
         continue;
      glEnableVertexAttribArray((GLuint)loc);
      glVertexAttribPointer((GLuint)loc, mesh_attributes[i].size, mesh_attributes[i].type,
            mesh_attributes[i].normalized, sizeof(rhi_vertex_t), (const GLvoid *)mesh_attributes[i].offset);
   }

   glBindVertexArray(0);
   glBindBuffer(GL_ARRAY_BUFFER, 0);
}

/******************************************************************************
 Framebuffers
******************************************************************************/

static void free_framebuffers(new3d_gl_t *gl)
{
   /* Names that are 0 are ignored */
   glDeleteFramebuffers(1, &gl->fbo);
   glDeleteRenderbuffers(1, &gl->depth_buffer);
   glDeleteTextures(1, &gl->colour);
   gl->fbo          = 0;
   gl->depth_buffer = 0;
   gl->colour       = 0;
}

static GLuint create_depth(int width, int height)
{
   GLuint buffer;

   glGenRenderbuffers(1, &buffer);
   glBindRenderbuffer(GL_RENDERBUFFER, buffer);
   glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH32F_STENCIL8, width, height);
   return buffer;
}

bool new3d_gl_resize(new3d_gl_t *gl, int width, int height)
{
   bool complete;

   free_framebuffers(gl);
   gl->width  = width;
   gl->height = height;

   glGenTextures(1, &gl->colour);
   glBindTexture(GL_TEXTURE_2D, gl->colour);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   gl->depth_buffer = create_depth(width, height);

   glGenFramebuffers(1, &gl->fbo);
   glBindFramebuffer(GL_FRAMEBUFFER, gl->fbo);
   glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gl->colour, 0);
   glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, gl->depth_buffer);
   complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
   return complete;
}

/******************************************************************************
 Set-up
******************************************************************************/

bool new3d_gl_init(new3d_gl_t *gl, bool *quads, bool edges)
{
   static const char *const fog_names[] =
      { "fogColour", "fogAttenuation", "fogAmbient", "spotFogColor", "spotEllipse" };
   bool ok;
   int i;

   memset(gl, 0, sizeof(*gl));

   gl->edges = edges;
#if !defined(ANDROID) && !defined(CORE_GLES)
   /* (the first for quads. All that have the second have it.) */
   if (has_extension("GL_ARB_conservative_depth") && has_extension("GL_ARB_clip_control"))
      gl->clip_control = (void (APIENTRY *)(GLenum, GLenum))gl_proc_address("glClipControl");
#endif
   ok = load_mesh_program(gl, *quads);
   if (!ok && *quads)
   {
      InfoLog("New3D: no quad rendering with this driver, quads are drawn as triangles.");
      glDeleteProgram(gl->mesh_program);
      *quads = false;
      ok = load_mesh_program(gl, false);
   }
   create_vertices(gl);
   gl->banks[0] = create_bank();
   gl->banks[1] = create_bank();

   gl->fog_program = gl_program_load(cover_vertex_shader, COUNT(cover_vertex_shader), fog_fragment_shader,
         COUNT(fog_fragment_shader));
   for (i = 0; i < 5; i++)
      gl->fog_loc[i] = glGetUniformLocation(gl->fog_program, fog_names[i]);

   gl->composite_program = gl_program_load(cover_vertex_shader, COUNT(cover_vertex_shader),
         composite_fragment_shader, COUNT(composite_fragment_shader));
   gl->composite_loc[0] = glGetUniformLocation(gl->composite_program, "tex0");
   gl->composite_loc[1] = glGetUniformLocation(gl->composite_program, "edgeAA");

   /* One for the line of sight of each priority layer */
   glGenBuffers(4, gl->los_buffers);
   for (i = 0; i < 4; i++)
   {
      glBindBuffer(GL_PIXEL_PACK_BUFFER, gl->los_buffers[i]);
      glBufferData(GL_PIXEL_PACK_BUFFER, 8, NULL, GL_DYNAMIC_READ);
   }
   glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   return ok;
}

void new3d_gl_free(new3d_gl_t *gl)
{
   glUseProgram(0);
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
   free_framebuffers(gl);
   glDeleteBuffers(1, &gl->vertices);
   glDeleteBuffers(4, gl->los_buffers);
   glDeleteVertexArrays(1, &gl->vertices_vao);
   glDeleteVertexArrays(1, &gl->empty_vao);
   glDeleteTextures(2, gl->banks);
   glDeleteProgram(gl->mesh_program);
   glDeleteProgram(gl->fog_program);
   glDeleteProgram(gl->composite_program);
   memset(gl, 0, sizeof(*gl));
}

/******************************************************************************
 Drawing
******************************************************************************/

void new3d_gl_white(GLuint target)
{
   glBindFramebuffer(GL_FRAMEBUFFER, target);
   glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
   glClear(GL_COLOR_BUFFER_BIT);
   glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void new3d_gl_scene_begin(new3d_gl_t *gl)
{
   glBindFramebuffer(GL_FRAMEBUFFER, gl->fbo);
   glClearColor(0.0f, 0.0f, 0.0f, 128.0f / 255.0f);  /* nothing there, and not translucent */
   glClear(GL_COLOR_BUFFER_BIT);
}

void new3d_gl_fog(new3d_gl_t *gl, const rhi_rect_t *rect, const float *rgba, float alpha, float attenuation, float ambient,
      const float *spot_rgb, const float *spot_ellipse)
{
   glViewport(rect->x, rect->y, rect->width, rect->height);
   glDepthMask(GL_FALSE);
   glDisable(GL_DEPTH_TEST);

   glBindVertexArray(gl->empty_vao);
   glUseProgram(gl->fog_program);
   glUniform4f(gl->fog_loc[0], rgba[0], rgba[1], rgba[2], alpha);
   glUniform1f(gl->fog_loc[1], attenuation);
   glUniform1f(gl->fog_loc[2], ambient);
   glUniform3fv(gl->fog_loc[3], 1, spot_rgb);
   glUniform4fv(gl->fog_loc[4], 1, spot_ellipse);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   glUseProgram(0);
   glBindVertexArray(0);

   glDisable(GL_BLEND);
   glDepthMask(GL_TRUE);
}

/* Which clip space z a frame buffer's depths are, if there is a choice */
static void set_depth_range(new3d_gl_t *gl, GLenum range)
{
   if (gl->clip_control)
      gl->clip_control(0x8CA1, range);    /* GL_LOWER_LEFT */
}

void new3d_gl_pass(new3d_gl_t *gl, bool line_of_sight)
{
   gl->line_of_sight = line_of_sight;
   glBindBuffer(GL_ARRAY_BUFFER, gl->vertices);
   glBindVertexArray(gl->vertices_vao);
   glUseProgram(gl->mesh_program);
   gl->mesh_dirty  = true;
   gl->model_dirty = true;

   set_depth_range(gl, 0x935F);        /* GL_ZERO_TO_ONE */
   glDepthFunc(GL_GEQUAL);
   glEnable(GL_DEPTH_TEST);
   glDepthMask(GL_TRUE);
   glDisable(GL_CULL_FACE);      /* the shader does it */
   glEnable(GL_STENCIL_TEST);
   glStencilMask(0xFF);
   glDisable(GL_BLEND);

   glClearDepth(0.0);
   glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

   glActiveTexture(GL_TEXTURE1);
   glBindTexture(GL_TEXTURE_2D, gl->banks[1]);
   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D, gl->banks[0]);
}

void new3d_gl_viewport(new3d_gl_t *gl, const new3d_viewport_t *vp)
{
   const GLint *loc = gl->mesh_loc;
   float lighting[6];

   lighting[0] = vp->sun_vector[0];
   lighting[1] = vp->sun_vector[1];
   lighting[2] = vp->sun_vector[2];
   lighting[3] = vp->sun_intensity;
   lighting[4] = vp->ambient_intensity;
   lighting[5] = 0.0f;

   glViewport(vp->rect.x, vp->rect.y, vp->rect.width, vp->rect.height);
   glUniform1f(loc[U_FOG_DENSITY], vp->fog_density);
   glUniform1f(loc[U_FOG_START], vp->fog_start);
   glUniform3fv(loc[U_FOG_COLOUR], 1, vp->fog_colour);
   glUniform1f(loc[U_FOG_ATTENUATION], vp->fog_attenuation);
   glUniform1f(loc[U_FOG_AMBIENT], vp->fog_ambient);
   glUniform3fv(loc[U_LIGHTING], 2, lighting);
   glUniform1i(loc[U_SUN_CLAMP], vp->sun_clamp);
   glUniform1i(loc[U_INTENSITY_CLAMP], vp->intensity_clamp);
   glUniform4fv(loc[U_SPOT_ELLIPSE], 1, vp->spot_ellipse);
   glUniform2fv(loc[U_SPOT_RANGE], 1, vp->spot_range);
   glUniform3fv(loc[U_SPOT_COLOUR], 1, vp->spot_colour);
   glUniform3fv(loc[U_SPOT_FOG_COLOUR], 1, vp->spot_fog_colour);
   glUniformMatrix4fv(loc[U_PROJECTION], 1, GL_FALSE, vp->projection);
   glUniform1i(loc[U_STEP15_LUMINOUS], vp->step == 0x15);
   glUniform1i(loc[U_EDGE_AA], gl->edges);
   glUniform1f(loc[U_COTA], vp->cota);
}

void new3d_gl_model(new3d_gl_t *gl, const new3d_model_t *model)
{
   const GLint *loc = gl->mesh_loc;

   glUniform1f(loc[U_MODEL_SCALE], model->scale);
   glUniform1f(loc[U_NODE_ALPHA], model->alpha);
   glUniformMatrix4fv(loc[U_MODEL_MATRIX], 1, GL_FALSE, model->matrix);

   gl->model_x     = model->texture_x;
   gl->model_y     = model->texture_y;
   gl->model_page  = model->page;
   gl->model_dirty = true;
}

/* Whether a uniform needs setting, for new3d_gl_draw() */
#define CHANGED(field) (dirty || mesh->field != set->field)

void new3d_gl_draw(new3d_gl_t *gl, const new3d_mesh_t *mesh)
{
   const GLint *loc        = gl->mesh_loc;
   const new3d_mesh_t *set = &gl->mesh;
   const bool dirty        = gl->mesh_dirty;
   const int page          = mesh->page ^ gl->model_page;

   if (dirty)
   {
      glUniform1i(loc[U_TEXTURE_BANK0], 0);
      glUniform1i(loc[U_TEXTURE_BANK1], 1);
   }
   if (CHANGED(textured))
      glUniform1i(loc[U_TEXTURE_ENABLED], mesh->textured);
   if (CHANGED(micro_texture))
      glUniform1i(loc[U_MICRO_TEXTURE], mesh->micro_texture);
   if (dirty || page != gl->texture_page)
      glUniform1i(loc[U_TEXTURE_PAGE], page);
   if (CHANGED(micro_min_lod))
      glUniform1f(loc[U_MICRO_MIN_LOD], mesh->micro_min_lod);
   if (CHANGED(micro_id))
      glUniform1i(loc[U_MICRO_ID], mesh->micro_id);
   if (gl->model_dirty || CHANGED(x) || CHANGED(y) || CHANGED(width) || CHANGED(height))
      glUniform4i(loc[U_TEX_INFO], mesh->x + gl->model_x, mesh->y + gl->model_y, mesh->width, mesh->height);
   if (CHANGED(format))
      glUniform1i(loc[U_TEX_TYPE], mesh->format);
   if (CHANGED(inverted))
      glUniform1i(loc[U_TEXTURE_INVERTED], mesh->inverted);
   if (CHANGED(alpha_test))
      glUniform1i(loc[U_ALPHA_TEST], mesh->alpha_test);
   if (CHANGED(trans_edge))
      glUniform1i(loc[U_TRANS_EDGE], mesh->trans_edge);
   if (CHANGED(texture_alpha))
      glUniform1i(loc[U_TEXTURE_ALPHA], mesh->texture_alpha);
   if (CHANGED(second_layer))
      glUniform1i(loc[U_TRANS_LAYER], mesh->second_layer);
   if (CHANGED(fog_intensity))
      glUniform1f(loc[U_FOG_INTENSITY], mesh->fog_intensity);
   if (CHANGED(lighting))
      glUniform1i(loc[U_LIGHT_ENABLED], mesh->lighting);
   if (CHANGED(shininess))
      glUniform1f(loc[U_SHININESS], mesh->shininess);
   if (CHANGED(specular))
      glUniform1i(loc[U_SPECULAR_ENABLED], mesh->specular);
   if (CHANGED(specular_value))
      glUniform1f(loc[U_SPECULAR_VALUE], mesh->specular_value);
   if (CHANGED(fixed_shading))
      glUniform1i(loc[U_FIXED_SHADING], mesh->fixed_shading);
   if (CHANGED(smooth_shading))
      glUniform1i(loc[U_SMOOTH_SHADING], mesh->smooth_shading);
   if (CHANGED(translator_map))
      glUniform1i(loc[U_TRANSLATOR_MAP], mesh->translator_map);
   if (CHANGED(wrap_u) || CHANGED(wrap_v))
      glUniform2i(loc[U_WRAP_MODE], mesh->wrap_u, mesh->wrap_v);

   /* One stencil state for both: a decal keeps its test whatever its line of
    * sight bit is */
   if (CHANGED(no_los_return) || CHANGED(layered))
   {
      if (mesh->layered || gl->line_of_sight)
         glEnable(GL_STENCIL_TEST);
      else
         glDisable(GL_STENCIL_TEST);
      if (mesh->layered)
      {
         /* Passes where no decal has been written. Only one that passes the
          * depth test too marks the pixel: were it to count when that fails,
          * hidden decals (e.g. on a tile behind a rise) would block visible
          * ones drawn later (Digital Bayou road). */
         glStencilFunc(GL_EQUAL, 0, 0x7F);
         glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
         glStencilMask(0x7F);
      }
      else if (gl->line_of_sight)
      {
         glStencilFunc(GL_ALWAYS, mesh->no_los_return ? 0x80 : 0, 0x80);
         glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
         glStencilMask(0x80);
      }

      /* PRO-1000 layered polygons are decals that must win against coplanar
       * non-layered polygons regardless of draw order. Depth is reverse z
       * (larger is closer), so scale it up slightly for them. Decal vertices
       * are 17.7 fixed point, so they can sit ~1/128 unit off their base
       * plane; at grazing angles that is ~0.1% of depth, often on the losing
       * side. 1/512 (~0.2%) covers it with margin. */
      glUniform1f(loc[U_LAYER_DEPTH_BIAS], mesh->layered ? 1.0f + 1.0f / 512.0f : 1.0f);
   }

   gl->mesh         = *mesh;
   gl->texture_page = page;
   gl->mesh_dirty   = false;
   gl->model_dirty  = false;

   glDrawArrays(gl->primitive, mesh->first_vertex, mesh->num_vertices);
}

void new3d_gl_scene_end(new3d_gl_t *gl, GLuint target)
{
   glBindBuffer(GL_ARRAY_BUFFER, 0);
   glDisable(GL_STENCIL_TEST);
   set_depth_range(gl, 0x935E);        /* GL_NEGATIVE_ONE_TO_ONE, the default */

   glBindFramebuffer(GL_FRAMEBUFFER, target);

   glViewport(0, 0, gl->width, gl->height);
   glDisable(GL_DEPTH_TEST);
   glDisable(GL_CULL_FACE);
   glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);    /* the alpha is premultiplied */
   glEnable(GL_BLEND);

   glActiveTexture(GL_TEXTURE0);
   glBindTexture(GL_TEXTURE_2D, gl->colour);

   glBindVertexArray(gl->empty_vao);
   glUseProgram(gl->composite_program);
   glUniform1i(gl->composite_loc[0], 0);
   glUniform1i(gl->composite_loc[1], gl->edges);
   glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
   glUseProgram(0);
   glBindVertexArray(0);
   glDisable(GL_BLEND);

   if (target)
      glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void new3d_gl_warm_up(new3d_gl_t *gl)
{
   static const float none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
   const GLuint colour        = gl->colour;
   rhi_vertex_t vertices[12];         /* a quad, or four triangles, of no size */
   new3d_viewport_t vp;
   new3d_model_t model;
   new3d_mesh_t mesh;

   memset(vertices, 0, sizeof(vertices));
   memset(&vp, 0, sizeof(vp));
   memset(&model, 0, sizeof(model));
   memset(&mesh, 0, sizeof(mesh));
   vp.rect.width     = 1;
   vp.rect.height    = 1;
   model.scale       = 1.0f;
   mesh.first_vertex = 0;             /* what is there is only uploaded later */
   mesh.num_vertices = COUNT(vertices);
   new3d_gl_upload_vertices(gl, 0, COUNT(vertices), vertices, false);

   new3d_gl_scene_begin(gl);
   new3d_gl_fog(gl, &vp.rect, none, 128.0f / 255.0f, 0.0f, 0.0f, none, none);
   new3d_gl_pass(gl, false);
   new3d_gl_viewport(gl, &vp);
   new3d_gl_model(gl, &model);
   new3d_gl_draw(gl, &mesh);
   mesh.layered = true;
   new3d_gl_draw(gl, &mesh);
   mesh.layered = false;
   new3d_gl_pass(gl, true);
   new3d_gl_viewport(gl, &vp);
   new3d_gl_draw(gl, &mesh);

   /* The composite, back into the scene and from another texture like it. The
    * frontend may have no framebuffer yet. */
   glGenTextures(1, &gl->colour);
   glBindTexture(GL_TEXTURE_2D, gl->colour);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
   glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
   glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
   new3d_gl_scene_end(gl, gl->fbo);
   glDeleteTextures(1, &gl->colour);
   gl->colour = colour;
   glFinish();
}

/******************************************************************************
 Line of sight
******************************************************************************/

void new3d_gl_los_request(new3d_gl_t *gl, int slot, int x, int y)
{
   glBindBuffer(GL_PIXEL_PACK_BUFFER, gl->los_buffers[slot]);
   glReadPixels(x, y, 1, 1, GL_DEPTH_STENCIL, GL_FLOAT_32_UNSIGNED_INT_24_8_REV, NULL);
   glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   gl->los_pending[slot] = true;
}

bool new3d_gl_los_result(new3d_gl_t *gl, int slot, float *depth, unsigned *stencil)
{
   const void *result;

   if (!gl->los_pending[slot])
      return false;
   gl->los_pending[slot] = false;

   glBindBuffer(GL_PIXEL_PACK_BUFFER, gl->los_buffers[slot]);
   result = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 8, GL_MAP_READ_BIT);
   if (result)
   {
      UINT32 bits;

      memcpy(depth, result, sizeof(*depth));
      memcpy(&bits, (const UINT8 *)result + 4, sizeof(bits));
      *stencil = bits & 0xFF;
      glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
   }
   glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
   return result != NULL;
}
