/* What the passes over the finished layers read: rhi_post_t (rhi.h) */
layout(push_constant) uniform Post
{
   vec4 rect;           /* the quad in clip space: x0, y0, x1, y1 */
   vec4 uv;             /* and its texture coordinates */
   vec4 a;
   vec4 b;
   vec4 c;
} post;
