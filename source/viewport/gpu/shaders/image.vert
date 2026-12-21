#version 440
// Same instances as solid.vert; color.a is the image's opacity.
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 rect;
layout(location = 2) in vec4 color;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_opacity;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    v_uv = corner;
    v_opacity = color.a;
    gl_Position = mvp * vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);
}
