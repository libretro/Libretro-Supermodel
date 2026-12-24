#pragma once

#ifndef _TEXTUREBANK_H_
#define _TEXTUREBANK_H_

#include "Types.h"
#include "OSD/libretro/gl_api.h"

// texture banks are a fixed size
// 2048x1024 pixels, each pixel is 16bits in size

namespace New3D {

	class TextureBank
	{
	public:
		TextureBank();
		~TextureBank();

		void AttachMemory(const UINT16* textureRam);
		void Bind();
		void UploadTextures(int level, int x, int y, int width, int height);

		// levels the hardware keeps, the 1x1 one is not among them
		static const int NumberOfLevels = 11;

		// The part of an upload that lies inside a level of the page. x and y are in the level, ramX and
		// ramY in the page as texture RAM holds it. Returns false if nothing is left.
		struct Rect { int x, y, width, height, ramX, ramY; };
		static bool ClipToLevel(int level, int x, int y, int width, int height, Rect& r);

	private:
		const UINT16* m_textureRam = nullptr;
		GLuint m_texID = 0;
	};

}

#endif
