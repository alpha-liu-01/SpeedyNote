#version 440
// An image, or a part of one, turned around a point.
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 rect;     // device pixels, before the turn
layout(location = 2) in vec4 source;   // part of the texture, 0..1
layout(location = 3) in vec4 outer;    // the whole image, to soften its edges
layout(location = 4) in vec4 turn;     // cosine, sine, centre
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_edge;  // distances to outer's left, top, right, bottom
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
};
void main()
{
    // Half a pixel more where the image ends, as in solid.vert
    vec2 from = rect.xy - 0.5 * vec2(equal(rect.xy, outer.xy));
    vec2 to = rect.zw + 0.5 * vec2(equal(rect.zw, outer.zw));
    vec2 p = mix(from, to, corner);
    v_uv = source.xy + (p - rect.xy) / (rect.zw - rect.xy) * (source.zw - source.xy);
    v_edge = vec4(p - outer.xy, outer.zw - p);
    vec2 d = p - turn.zw;
    gl_Position = mvp * vec4(turn.zw + vec2(d.x * turn.x - d.y * turn.y,
                                            d.x * turn.y + d.y * turn.x), 0.0, 1.0);
}
