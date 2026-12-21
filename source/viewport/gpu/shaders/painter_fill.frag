#version 440
// Canvas Painter custom brush: one colour (CanvasPainterRenderer). Replaces the
// built-in shader, whose per-pixel cost some mobile GPUs can't afford.
// data1: premultiplied colour
QC_INCLUDE "customfrag.glsl"
void main()
{
    float edge = min(1.0, (1.0 - abs(texCoord.x * 2.0 - 1.0)) * alphaMult) * min(1.0, texCoord.y);
    fragColor = data1 * (globalAlpha * smoothstep(0.0, 1.0, edge));
}
