#ifndef _VBO_H_
#define _VBO_H_

#include "OSD/libretro/gl_api.h"

class VBO
{
public:
	VBO();

	void Create			(GLenum target, GLenum usage, GLsizeiptr size, const void* data=nullptr);
	void BufferSubData	(GLintptr offset, GLsizeiptr size, const GLvoid* data);
	void UpdateDynamic	(GLintptr offset, GLsizeiptr size, const GLvoid* data);
	void* MapDynamic	(GLintptr offset, GLsizeiptr size);		// write-only, may return NULL
	void UnmapDynamic	(GLsizeiptr written);					// bytes written from the start of the mapped range
	bool AppendData		(GLsizeiptr size, const GLvoid* data);
	void Reset			();		// don't delete data, just go back to start
	void Destroy		();
	void Bind			(bool enable);
	int  GetSize		() const;
	int  GetCapacity	() const;

private:
	GLuint		m_id;
	GLenum		m_target;
	int			m_capacity;
	int			m_size;
};

#endif
