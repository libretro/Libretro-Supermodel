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
* New3D.h
*
* Header file defining the CNew3D class: OpenGL Real3D graphics engine.
*/

#ifndef INCLUDED_NEW3D_H
#define INCLUDED_NEW3D_H

#include <memory>
#include <unordered_map>
#include <deque>
#include <retro_atomic.h>
#include "OSD/libretro/gl_api.h"
#include "Types.h"
#include "Graphics/IRender3D.h"
#include "Model.h"
#include "Mat4.h"
#include "R3DShader.h"
#include "VBO.h"
#include "R3DData.h"
#include "Plane.h"
#include "Vec.h"
#include "R3DScrollFog.h"
#include "PolyHeader.h"
#include "R3DFrameBuffers.h"
#include "TextureBank.h"
#include "Graphics/RHI/rhi.h"

namespace New3D {

// Storage for the per-model material lookup, rewound for every model. The heap is only
// used by models with more materials than fit here.
struct SortArena
{
	size_t used = 0;
	alignas(16) unsigned char data[16 * 1024];
};

template <typename T>
struct SortAllocator
{
	typedef T value_type;

	SortArena* arena;

	explicit SortAllocator(SortArena* a) : arena(a) {}
	template <typename U> SortAllocator(const SortAllocator<U>& o) : arena(o.arena) {}

	T* allocate(size_t n)
	{
		const size_t bytes = (n * sizeof(T) + 15) & ~(size_t)15;

		if (bytes <= sizeof(arena->data) - arena->used) {
			T* p = (T*)(arena->data + arena->used);
			arena->used += bytes;
			return p;
		}
		return (T*)::operator new(n * sizeof(T));
	}

	void deallocate(T* p, size_t)
	{
		const unsigned char* c = (const unsigned char*)p;

		if (c < arena->data || c >= arena->data + sizeof(arena->data)) {
			::operator delete(p);
		}
	}

	template <typename U> bool operator==(const SortAllocator<U>& o) const { return arena == o.arena; }
	template <typename U> bool operator!=(const SortAllocator<U>& o) const { return arena != o.arena; }
};

class CNew3D final : public IRender3D
{
public:
	/*
	* RenderFrame(void):
	*
	* Renders the complete scene database. Must be called between BeginFrame() and
	* EndFrame(). This function traverses the scene database and builds up display
	* lists.
	*/
	void RenderFrame(void);

	/*
	* BeginFrame(void):
	*
	* Prepare to render a new frame. Must be called once per frame prior to
	* drawing anything.
	*/
	void BeginFrame(void);

	/*
	* EndFrame(void):
	*
	* Signals the end of rendering for this frame. Must be called last during
	* the frame.
	*/
	void EndFrame(void);

	/*
	* UploadTextures(x, y, width, height):
	*
	* Signals that a portion of texture RAM has been updated.
	*
	* Parameters:
	*		x		X position within texture RAM.
	*		y		Y position within texture RAM.
	*		width	Width of texture data in texels.
	*		height	Height.
	*/
	void UploadTextures(unsigned level, unsigned x, unsigned y, unsigned width, unsigned height);

	/*
	* AttachMemory(cullingRAMLoPtr, cullingRAMHiPtr, polyRAMPtr, vromPtr,
	* 				textureRAMPtr):
	*
	* Attaches RAM and ROM areas. This must be done prior to any rendering
	* otherwise the program may crash with an access violation.
	*
	* Parameters:
	*		cullingRAMLoPtr		Pointer to low culling RAM (4 MB).
	*		cullingRAMHiPtr		Pointer to high culling RAM (1 MB).
	*		polyRAMPtr			Pointer to polygon RAM (4 MB).
	*		vromPtr				Pointer to video ROM (64 MB).
	*		textureRAMPtr		Pointer to texture RAM (8 MB).
	*/
	void AttachMemory(const UINT32 *cullingRAMLoPtr,
		const UINT32 *cullingRAMHiPtr, const UINT32 *polyRAMPtr,
		const UINT32 *vromPtr, const UINT16 *textureRAMPtr);

	/*
	* SetStepping(stepping):
	*
	* Sets the Model 3 hardware stepping, which also determines the Real3D
	* functionality. The default is Step 1.0. This should be called prior to
	* any other emulation functions and after Init().
	*
	* Parameters:
	*   stepping  0x10 for Step 1.0, 0x15 for Step 1.5, 0x20 for Step 2.0, or
	*             0x21 for Step 2.1. Anything else defaults to 1.0.
	*/
	void SetStepping(int stepping);

	/*
	* Init(xOffset, yOffset, xRes, yRes, totalXRes, totalYRes):
	*
	* One-time initialization of the context. Must be called before any other
	* members (meaning it should be called even before being attached to any
	* other objects that want to use it).
	*
	* External shader files are loaded according to configuration settings.
	*
	* Parameters:
	*		xOffset		X offset of the viewable area within OpenGL display
	*                  surface, in pixels.
	*		yOffset		Y offset.
	*		xRes		Horizontal resolution of the viewable area.
	*		yRes		Vertical resolution.
	*		totalXRes	Horizontal resolution of the complete display area.
	*		totalYRes	Vertical resolution.
	*
	* Returns:
	*		OKAY if successful, otherwise FAILED if a non-recoverable error
	*		occurred. Any allocated memory will not be freed until the
	*		destructor is called. Prints own error messages.
	*/
	Result Init(unsigned xOffset, unsigned yOffset, unsigned xRes, unsigned yRes, unsigned totalXRes, unsigned totalYRes, unsigned aaTarget);

	/*
	* SetRenderTarget(fbo):
	*
	* Sets the framebuffer the finished 3D layer is drawn to. May change every
	* frame.
	*/
	void SetRenderTarget(unsigned fbo) { m_aaTarget = fbo; }

	/*
	* SetSunClamp(bool enable);
	*
	* Sets or unsets the clamped light model
	*
	* Parameters:
	*		enable	Set clamp mode
	*/
	void SetSunClamp(bool enable);

	/*
	* SetBlockCulling(bool enable);
	*
	* When enabled, clears screen to white and disables 3D rendering
	*
	* Parameters:
	*		enable	Set block culling
	*/
	void SetBlockCulling(bool enable);

	/*
	* GetLosValue(int layer);
	*
	* Gets the line of sight value for the priority layer
	*
	* Parameters:
	*		layer	Priority layer to read from
	*/
	float GetLosValue(int layer);

	/*
	* CRender3D(config):
	* ~CRender3D(void):
	*
	* Constructor and destructor.
	*
	* Parameters:
	*   config    Run-time configuration.
	*   gameName  ROM set.
	*   rhi       What to draw with, null for OpenGL.
	*/
	CNew3D(const Util::Config::Node &config, const std::string& gameName, const rhi_backend_t* rhi = nullptr);
	~CNew3D(void);

private:
	/*
	* Private Members
	*/

	// Real3D address translation
	const UINT32 *TranslateCullingAddress(UINT32 addr);
	const UINT32 *TranslateModelAddress(UINT32 addr);
	const UINT32 *ModelMemoryEnd(const UINT32 *data) const;	// one past the end of the memory a model lives in

	// Matrix stack
	void MultMatrix(UINT32 matrixOffset, Mat4& mat);
	void InitMatrixStack(UINT32 matrixBaseAddr, Mat4& mat);
	void ResetMatrix(Mat4& mat) const;
	void SaveCoordSysRot();

	// Scene database traversal
	bool DrawModel(UINT32 modelAddr);
	void DescendCullingNode(UINT32 addr);
	void DescendPointerList(UINT32 addr);
	void DescendNodePtr(UINT32 nodeAddr);
	void RenderViewport(UINT32 addr);

	// building the scene
	int	GetTexFormat(int originalFormat, bool contour) const;
	void SetMeshValues(SortingMesh *currentMesh, PolyHeader &ph);
	void CacheModel(Model *m, const UINT32 *data);
	void MapRamVerts();
	int  AddRamVerts(const FVertex* verts, int count);		// returns the vbo index of the first vertex, or -1 if the slot is full
	void FlushRamVerts();
	size_t RomVertCount() const;							// rom vertices that are in the vertex memory
	void CopyVertexData(const R3DPoly& r3dPoly, std::vector<FVertex>& vertexArray);
	void GetCoordinates(int width, int height, UINT16 uIn, UINT16 vIn, float uvScale, float& uOut, float& vOut) const;

	void DrawRhiLayers();
	bool RenderScene(int priority, bool renderOverlay, Layer layer);		// returns if has overlay plane
	void DrawFogQuad(const Viewport& vp, float rgba[4], float attenuation, float ambient, float spotRGB[3], float spotEllipse[4]);
	bool IsDynamicModel(UINT32 *data) const;				// check if the model has a colour palette
	bool IsVROMModel(UINT32 modelAddr) const;
	void DrawScrollFog();
	void DrawAmbientFog();
	bool SkipLayer(int layer);
	void SetRenderStates();
	void DisableRenderStates();
	void SetRhiViewport(const Viewport& vp);
	void SetRhiModel(const Model& m);
	void DrawRhiMesh(const Mesh& mesh);
	void TranslateLosPosition(int inX, int inY, int& outX, int& outY) const;
	bool ProcessLos(int priority);
	void CollectLosResults();
	bool HasTransparentMeshes(int priority, bool renderOverlay) const;
	void CalcViewport(Viewport* vp);
	void TranslateTexture(unsigned& x, unsigned& y, int width, int height, int& page) const;
	void UploadBank(int page, int level, int x, int y, int width, int height);

	/*
	* Data
	*/

	// Misc
	std::string m_gameName;
	int m_numPolyVerts;
	GLenum m_primType;

	// GPU configuration
	retro_atomic_int_t m_sunClamp;
	retro_atomic_int_t m_blockCulling;
	bool m_noWhiteFlash;

	// Stepping
	int		m_step;
	int		m_offset;			// offset to subtract for words 3 and higher of culling nodes
	float	m_vertexFactor;		// fixed-point conversion factor for vertices
	float	m_textureNPFactor;	// fixed-point conversion factor for texture NP values

	// Memory (passed from outside)
	const UINT32	*m_cullingRAMLo;	// 4 MB
	const UINT32	*m_cullingRAMHi;	// 1 MB
	const UINT32	*m_polyRAM;			// 4 MB
	const UINT32	*m_vrom;			// 64 MB
	const UINT16	*m_textureRAM;		// 8 MB

	// Resolution and scaling factors (to support resolutions higher than 496x384) and offsets
	float		m_xRatio, m_yRatio;
	unsigned	m_xOffs, m_yOffs;
	unsigned	m_xRes, m_yRes;           // resolution of Model 3's 496x384 display area within the window
	unsigned 	m_totalXRes, m_totalYRes; // total OpenGL window resolution
	bool		m_wideScreen;

	// Real3D Base Matrix Pointer
	const float	*m_matrixBasePtr;
	UINT32 m_colorTableAddr = 0x400;		// address of color table in polygon RAM
	float m_coordSysRot[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
	LODBlendTable* m_LODBlendTable;

	NodeAttributes	m_nodeAttribs;
	Mat4			m_modelMat;				// current modelview matrix

	// Line of sight value for each priority layer, as the bits of a float. The 3D is rendered in one thread,
	// which collects the results of a frame, and the CPU, which sees those of the previous one, is in another.
	float m_losCollected[4] = { 0,0,0,0 };
	retro_atomic_int_t m_losVisible[4];

	Vertex			m_prev[4];				// these are class variables because sega bass fishing starts meshes with shared vertices from the previous one
	UINT16			m_prevTexCoords[4][2];	// basically relying on undefined behavour

	std::vector<Node>	 m_nodes;				// this represents the entire render frame
	std::vector<std::vector<Model>> m_modelPool;	// model arrays of past frames, reused by the next nodes
	std::vector<FVertex> m_polyBufferRam;		// dynamic polys that did not fit in the mapped range
	std::vector<FVertex> m_polyBufferRom;		// rom polys that are not in the vbo yet
	std::unordered_map<UINT32, std::vector<Mesh>> m_romMap;	// a hash table for all the ROM models. The meshes don't have model matrices or tex offsets yet
	bool m_romOverflow = false;				// rom vertex memory is full, start again next frame
	std::deque<std::vector<Mesh>> m_dynMeshes;	// meshes of this frame's dynamic models
	size_t m_dynMeshCount = 0;
	std::vector<SortingMesh> m_sortMeshes;		// CacheModel() scratch, keeps its vertex storage
	SortArena m_sortArena;
	FVertex* m_ramMap = nullptr;				// mapped part of the current ram slot, only valid while the scene is built
	int m_ramMapVerts = 0;						// size of the mapped part
	int m_ramVerts = 0;							// dynamic vertices this frame, mapped part first and then m_polyBufferRam
	const rhi_backend_t* m_rhi;				// what is drawn with, null for the OpenGL objects in m_gl
	rhi_draw_t m_rhiDraw;					// constants of the current model and mesh
	int m_rhiTransX = 0;
	int m_rhiTransY = 0;
	int m_rhiTransPage = 0;
	int m_rhiRomVerts = 0;					// rom vertices the backend holds

	GLuint m_losPBO[4];
	bool m_losPendingRead[4];

	GLuint m_vao;
	VBO m_vbo;								// large VBO: [ROM_VERTS][RAM_VERTS_slot0][RAM_VERTS_slot1]
	int m_ramSlot = 0;						// alternates 0/1 each frame so write slot != GPU read slot → avoids GLES3 sync stall
	R3DShader m_r3dShader;

	struct GLObjects						// objects that are made of OpenGL calls when constructed
	{
		TextureBank textureBank[2];
		R3DScrollFog scrollFog;
		R3DFrameBuffers frameBuffers;

		explicit GLObjects(const Util::Config::Node &config) : scrollFog(config) {}
	};
	std::unique_ptr<GLObjects> m_gl;
	GLuint m_aaTarget;						// optional, maybe zero

	struct
	{
		float bnlu;
		float bnlv;
		float bntu;
		float bntw;
		float bnru;
		float bnrv;
		float bnbu;
		float bnbw;
		float correction;
	} m_planes;	
};

} // New3D

#endif  // INCLUDED_NEW3D_H
