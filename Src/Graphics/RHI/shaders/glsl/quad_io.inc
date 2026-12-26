/* What quad.vert hands to quad.frag: the whole quad at every fragment, and
 * where the fragment is in it. X is out or in. */
layout(location = 0)  X vec4 q_v01;                  /* corners 0 to 3 relative to the fragment, times clip space w: */
layout(location = 1)  X vec4 q_v23;                  /* that is linear however a polygon is clipped */
layout(location = 2)  X vec4 q_area;                 /* of the triangles it makes with each edge, doubled. The same. */
layout(location = 3)  X vec4 q_bary;                 /* w: clip space w */
layout(location = 4)  flat X vec4 q_oneOverW;
layout(location = 5)  flat X vec4 q_colour;
layout(location = 6)  flat X vec4 q_tex23;           /* these are divided by w. Corners 0 and 1 are in q_normal*.w */
layout(location = 7)  flat X vec4 q_view0;           /* w: fixed shade */
layout(location = 8)  flat X vec4 q_view1;
layout(location = 9)  flat X vec4 q_view2;
layout(location = 10) flat X vec4 q_view3;
layout(location = 11) flat X vec4 q_normal0;         /* w: texture x, y of corner 0, x, y of corner 1 */
layout(location = 12) flat X vec4 q_normal1;
layout(location = 13) flat X vec4 q_normal2;
layout(location = 14) flat X vec4 q_normal3;
layout(location = 15) flat X vec2 q_lodBase;         /* y: 1 is a triangle */
