#version 450
#include "../Geometry/gbuffer_position.glsl"
#include "../Geometry/gbuffer_geometry.glsl"
#include "../Geometry/relative_material.glsl"
#include "coverage.glsl"
layout(location=0) in vec3 worldNormal;
layout(location=1) in vec3 viewPosition;
layout(location=2) in vec3 vertexColor;
layout(location=3) flat in vec2 presentation;
layout(location=0) out vec2 gPosition;
layout(location=1) out vec3 gNormal;
layout(location=2) out vec4 gColor;
layout(location=3) out vec3 gOther;
void main()
{
    float geometryTag=geGBufferGeometryTag(dFdx(viewPosition),dFdy(viewPosition));
    meteorCoverage(presentation.x);
    float heat=clamp(presentation.y,0.0,1.0);
    gNormal=normalize(worldNormal);
    // A restrained hot crust under the dedicated fire effect. Vertex colours
    // remain the authored lunar material after impact/cooling.
    gColor=vec4(mix(clamp(vertexColor,0.0,1.0),vec3(0.65,0.12,0.018),heat*0.36),GE_CAMERA_RELATIVE_MATERIAL);
    gOther=vec3(0.0,0.93,1.0);
    gPosition=geGBufferPackPosition(viewPosition,heat>0.001?heat*0.18:geometryTag);
}
