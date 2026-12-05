#version 450
#include "../Geometry/camera_relative.glsl"
#include "instances.glsl"
uniform int offsetShadow;
layout(location=0) in vec3 a_Position;
layout(location=0) flat out float visibility;
void main()
{
    MeteorInstance item=meteor.meteors[gl_InstanceID];
    visibility=item.presentation.x;
    gl_Position=geRelativeShadowMatrix(offsetShadow)*item.model*vec4(a_Position,1);
}
