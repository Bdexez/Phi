#version 450
// Colour writes are masked in this pipeline.
layout(location = 0) out vec4 unusedColor;
void main() { unusedColor = vec4(0.0); }
