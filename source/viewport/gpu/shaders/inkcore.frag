#version 440
// Only the pixels a stroke covers completely. A translucent stroke draws these
// first, so that where it crosses itself no soft edge gets there before them.
layout(location = 0) in vec2 v_local;
layout(location = 1) in mediump float v_halfWidth;
layout(location = 2) in mediump vec4 v_color;
layout(location = 0) out vec4 fragColor;
void main()
{
    if (length(v_local) > v_halfWidth - 0.5)
        discard;
    fragColor = v_color;
}
