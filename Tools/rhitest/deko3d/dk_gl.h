/* dk_gl.h: see dk_gl.c. */
#ifndef DK_GL_H
#define DK_GL_H

#include <deko3d.h>

/* A device, as RetroArch makes it, with an OpenGL context behind it.
 * shaders: the directory with the GLSL the DKSH were made from. */
DkDevice dkgl_start(const char *shaders);
void     dkgl_stop(DkDevice device);
/* the GPU gets as far as it does when the last `behind` submissions are
 * still to come */
void     dkgl_run(unsigned behind);
/* an image's pixels, four bytes each, the first row of its memory first */
int      dkgl_read(const DkImage *image, unsigned char *rgba, unsigned w, unsigned h);
/* waits for the GPU are the test's from here on, or the backend's */
void     dkgl_may_wait(int yes);

extern unsigned dkgl_errors, dkgl_draws;

#endif
