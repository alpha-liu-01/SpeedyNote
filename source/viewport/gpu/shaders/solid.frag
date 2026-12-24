#version 440
// Exact area coverage of an axis-aligned rectangle over the unit pixel.
layout(location = 0) in vec4 v_edge;
layout(location = 1) in vec4 v_color;
layout(location = 0) out vec4 fragColor;
void main()
{
    vec2 c = clamp(min(v_edge.xy, vec2(0.5)) + min(v_edge.zw, vec2(0.5)), 0.0, 1.0);
    fragColor = v_color * (c.x * c.y);
}
