#version 440
// A stroke is one triangle strip: a pair of vertices per point, plus a pair
// beyond each end that carries the round cap. Positions stay in container
// units, so a zoom changes the uniforms only; the half pixel that the
// antialiased edge needs is added here, in device pixels.
//
// Runs hundreds of thousands of times per frame on dense pages, so it does no
// more than it must and passes on as few bits as it can.
layout(location = 0) in vec2 centre;   // container units
layout(location = 1) in vec4 shape;    // outward direction, half-width, side
layout(location = 2) in vec4 color;    // premultiplied
layout(location = 0) out vec2 v_local; // device pixels from the centreline
layout(location = 1) out mediump float v_halfWidth;
layout(location = 2) out mediump vec4 v_color;
layout(std140, binding = 0) uniform buf {
    vec2 unit;    // clip space per container unit
    vec2 origin;  // clip space
    vec2 pixel;   // clip space per device pixel
    float pixelsPerUnit;
};
void main()
{
    float halfWidth = shape.z * pixelsPerUnit;
    float reach = halfWidth + 0.5;
    float side = sign(shape.w);               // +1 left, -1 right
    float cap = (abs(shape.w) - 1.0) * 0.5;   // 1 beyond an end, else 0
    v_local = vec2(cap, side) * reach;
    v_halfWidth = halfWidth;
    v_color = color;
    gl_Position = vec4(origin + centre * unit + shape.xy * (reach * pixel), 0.0, 1.0);
}
