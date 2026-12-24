#version 440
// Coverage of a pixel by a box: sharp or round corners, filled or an outline
// around its edge. Sharp ones can be dashed, and end hard where a line goes on in
// the next box, so that each pixel belongs to one of the two.
layout(location = 0) in vec2 v_local;
layout(location = 1) in vec4 v_size;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec4 v_dash;
layout(location = 0) out vec4 fragColor;

/// Of a band w to both sides, d away.
float band(float d, float w)
{
    return clamp(min(d + w, 0.5) - max(d - w, -0.5), 0.0, 1.0);
}

void main()
{
    float radius = v_size.z;
    float outline = v_size.w;
    float coverage;
    if (radius > 0.0) {
        vec2 q = abs(v_local) - v_size.xy + radius;
        float outside = length(max(q, 0.0));
        coverage = outline > 0.0
            ? band(outside + min(max(q.x, q.y), 0.0) - radius, outline)
            : band(outside, radius);
    } else {
        float from = v_size.x + v_local.x;
        float to = v_size.x - v_local.x;
        float begin = mod(v_dash.w, 2.0) > 0.5 ? step(0.0, from) : clamp(from + 0.5, 0.0, 1.0);
        float end = v_dash.w > 1.5 ? 1.0 - step(to, 0.0) : clamp(to + 0.5, 0.0, 1.0);
        coverage = band(v_local.y, v_size.y) * max(begin + end - 1.0, 0.0);
        if (v_dash.x > 0.0) {
            float s = mod(v_dash.z + from, v_dash.x);
            coverage *= min(clamp(min(s, v_dash.y - s) + 0.5, 0.0, 1.0)
                                + clamp(s - v_dash.x + 0.5, 0.0, 1.0), 1.0);
        }
    }
    fragColor = v_color * coverage;
}
