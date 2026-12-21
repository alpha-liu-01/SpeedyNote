#version 440
// One instance per rectangle, in device pixels. The quad is half a pixel larger
// on every side so the fragment shader can cover partly filled edge pixels.
layout(location = 0) in vec2 corner;   // 0..1
layout(location = 1) in vec4 rect;     // left, top, right, bottom
layout(location = 2) in vec4 color;    // premultiplied
layout(location = 0) out vec4 v_edge;  // distances to left, top, right, bottom
layout(location = 1) out vec4 v_color;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    vec2 p = mix(rect.xy - 0.5, rect.zw + 0.5, corner);
    v_edge = vec4(p - rect.xy, rect.zw - p);
    v_color = color;
    gl_Position = mvp * vec4(p, 0.0, 1.0);
}
