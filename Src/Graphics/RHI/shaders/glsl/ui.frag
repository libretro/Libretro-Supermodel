#version 450
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_colour;
layout(location = 0) out vec4 fragColour;

void main()
{
   fragColour = v_colour * textureLod(tex, v_uv, 0.0);
}
