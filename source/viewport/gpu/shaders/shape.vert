#version 440
// A box in any direction, its outline, or a dashed line: see shape.frag. The quad
// is half a pixel larger on every side, for the soft edge.
layout(location = 0) in vec2 corner;   // 0..1
layout(location = 1) in vec4 place;    // centre, direction of its length
layout(location = 2) in vec4 size;     // half its length and width, corner radius, outline
layout(location = 3) in vec4 color;    // premultiplied
layout(location = 4) in vec4 dash;     // period, length, start, hard ends
layout(location = 0) out vec2 v_local; // device pixels from the centre, along and across
layout(location = 1) out vec4 v_size;
layout(location = 2) out vec4 v_color;
layout(location = 3) out vec4 v_dash;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    vec2 p = (corner * 2.0 - 1.0) * (size.xy + size.w + 0.5);
    v_local = p;
    v_size = size;
    v_color = color;
    v_dash = dash;
    vec2 at = place.xy + place.zw * p.x + vec2(-place.w, place.z) * p.y;
    gl_Position = mvp * vec4(at, 0.0, 1.0);
}
