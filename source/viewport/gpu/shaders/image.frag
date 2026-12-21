#version 440
layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_opacity;
layout(location = 0) out vec4 fragColor;
layout(binding = 1) uniform sampler2D tex;  // premultiplied
void main()
{
    fragColor = texture(tex, v_uv) * v_opacity;
}
