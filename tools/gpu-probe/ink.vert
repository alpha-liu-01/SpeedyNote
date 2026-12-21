#version 440
layout(location = 0) in vec2 pos;
layout(location = 1) in float alpha;
layout(location = 0) out float v_alpha;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 color;
};
void main()
{
    v_alpha = alpha;
    gl_Position = mvp * vec4(pos, 0.0, 1.0);
}
