#version 450
#include "coverage.glsl"
layout(location=0) flat in float visibility;
void main() { meteorCoverage(visibility); }
