#version 450 core

// Presentation-space overlay: independent of exposure, bloom and environment.
uniform float uOpacity;
layout(location = 0) out vec4 color;
void main()
{
    color = vec4(0.0, 0.0, 0.0, uOpacity);
}
