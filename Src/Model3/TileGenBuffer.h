#ifndef _TILEGENBUFFER_H_
#define _TILEGENBUFFER_H_

#include "Types.h"
#include <cstring>

struct TileGenBuffer
{
	TileGenBuffer() : data{ 0 }, used(false) {}

	UINT32* GetLine(int number) { return data + (512 * number); };
	void	Clear() { if (used) std::memset(data, 0, sizeof(data)); used = false; }

	UINT32 data[512 * 384];
	bool used;		// has visible pixels. If not the buffer is all zero and doesn't have to be cleared, uploaded or drawn.
};

#endif
