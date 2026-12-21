#version 440
// A stroke is one triangle strip: a pair of vertices per point, plus a pair
// beyond each end that carries the round cap. Positions stay in container
// units, so a zoom changes the uniforms only; the half pixel that the
// antialiased edge needs is added here, in device pixels.
layout(location = 0) in vec2 centre;   // container units
layout(location = 1) in vec4 shape;    // outward direction, half-width, side
layout(location = 2) in vec4 color;    // premultiplied
layout(location = 0) out vec2 v_local; // device pixels from the centreline
layout(location = 1) out float v_halfWidth;
layout(location = 2) out vec4 v_color;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;     // device pixels to clip space
    vec4 place;   // container origin (device pixels), device pixels per unit
};
void main()
{
    float halfWidth = shape.z * place.z;
    float reach = halfWidth + 0.5;
    float side = sign(shape.w);               // +1 left, -1 right
    float cap = (abs(shape.w) - 1.0) * 0.5;   // 1 beyond an end, else 0
    v_local = vec2(cap, side) * reach;
    v_halfWidth = halfWidth;
    v_color = color;
    gl_Position = mvp * vec4(place.xy + centre * place.z + shape.xy * reach, 0.0, 1.0);
}
