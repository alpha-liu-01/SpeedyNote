#version 440
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_edge;
layout(location = 0) out vec4 fragColor;
layout(binding = 1) uniform sampler2D tex;  // premultiplied
void main()
{
    vec2 c = clamp(min(v_edge.xy, v_edge.zw) + 0.5, 0.0, 1.0);
    fragColor = texture(tex, v_uv) * (c.x * c.y);
}
