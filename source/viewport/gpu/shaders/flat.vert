#version 440
// Same instances as solid.vert, for rectangles on whole pixels: no soft edge.
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 rect;     // left, top, right, bottom
layout(location = 2) in vec4 color;    // opaque
layout(location = 0) out vec4 v_color;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    v_color = color;
    gl_Position = mvp * vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
}
