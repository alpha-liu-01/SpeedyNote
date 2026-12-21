#version 440
layout(location = 0) in float v_alpha;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 mvp;
    vec4 color;
};
void main()
{
    float a = color.a * v_alpha;
    fragColor = vec4(color.rgb * a, a);  // premultiplied
}
