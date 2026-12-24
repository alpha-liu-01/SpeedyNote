#version 440
// The cheapest pixel there is: paper covers the whole screen every frame.
layout(location = 0) in vec4 v_color;
layout(location = 0) out vec4 fragColor;
void main()
{
    fragColor = v_color;
}
