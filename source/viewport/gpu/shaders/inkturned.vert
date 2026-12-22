#version 440
// ink.vert for selected strokes, which can be turned and scaled. They keep their
// thickness. A shader of its own, because all other ink needs less work per vertex.
layout(location = 0) in vec2 centre;   // units of their own
layout(location = 1) in vec4 shape;
layout(location = 2) in vec4 color;
layout(location = 0) out vec2 v_local;
layout(location = 1) out mediump float v_halfWidth;
layout(location = 2) out mediump vec4 v_color;
layout(std140, binding = 0) uniform buf {
    vec2 unit;    // device pixels: where a step along x leads
    vec2 origin;  // clip space
    vec2 pixel;   // clip space per device pixel
    float pixelsPerUnit;  // for the thickness
};
vec2 turned(vec2 v, vec2 by)
{
    return vec2(v.x * by.x - v.y * by.y, v.x * by.y + v.y * by.x);
}
void main()
{
    float halfWidth = shape.z * pixelsPerUnit;
    float reach = halfWidth + 0.5;
    float side = sign(shape.w);
    float cap = (abs(shape.w) - 1.0) * 0.5;
    v_local = vec2(cap, side) * reach;
    v_halfWidth = halfWidth;
    v_color = color;
    vec2 p = turned(centre, unit) + turned(shape.xy, normalize(unit)) * reach;
    gl_Position = vec4(origin + p * pixel, 0.0, 1.0);
}
