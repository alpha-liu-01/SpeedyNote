#version 440
// Coverage of a pixel by a band as wide as the stroke, so lines thinner than a
// pixel fade instead of breaking up.
layout(location = 0) in vec2 v_local;
layout(location = 1) in mediump float v_halfWidth;
layout(location = 2) in mediump vec4 v_color;
layout(location = 0) out vec4 fragColor;
void main()
{
    float d = length(v_local);
    float coverage = clamp(min(d + v_halfWidth, 0.5) - max(d - v_halfWidth, -0.5), 0.0, 1.0);
    if (coverage <= 0.0)
        discard;  // must not mark the stencil of a translucent stroke
    fragColor = v_color * coverage;
}
