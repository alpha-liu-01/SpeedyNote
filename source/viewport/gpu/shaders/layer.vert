#version 440
// A layer drawn into a texture as large as the view, put where it was drawn.
// Same instances as solid.vert, on whole pixels.
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 rect;
layout(location = 2) in vec4 color;    // 1 / texture size, opacity, 1 if upside down
layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_opacity;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    vec2 p = mix(rect.xy, rect.zw, corner);
    v_uv = p * color.xy;
    v_uv.y = mix(v_uv.y, 1.0 - v_uv.y, color.w);
    v_opacity = color.z;
    gl_Position = mvp * vec4(p, 0.0, 1.0);
}
