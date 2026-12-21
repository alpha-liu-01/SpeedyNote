#version 440
// Same instances as solid.vert; color is the part of the image to show.
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 rect;
layout(location = 2) in vec4 color;    // left, top, right, bottom, 0..1
layout(location = 0) out vec2 v_uv;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    v_uv = mix(color.xy, color.zw, corner);
    gl_Position = mvp * vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
}
