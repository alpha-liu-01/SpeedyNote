#version 440
// Canvas Painter custom brush: an image, without the built-in shader's cost
// (CanvasPainterRenderer).
// data1: texture coordinate = xy + position * zw
QC_INCLUDE "customfrag.glsl"
void main()
{
    fragColor = texture(tex, data1.xy + fragCoord * data1.zw) * globalAlpha;
}
