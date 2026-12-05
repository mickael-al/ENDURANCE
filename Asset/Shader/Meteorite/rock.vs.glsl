#version 450
#include "instances.glsl"
layout(std430,binding=0) readonly buffer Camera { vec3 camPos; mat4 view; mat4 invView; mat4 proj; } camera;
layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=2) in vec3 a_Color;
layout(location=0) out vec3 worldNormal;
layout(location=1) out vec3 viewPosition;
layout(location=2) out vec3 vertexColor;
layout(location=3) flat out vec2 presentation;
void main()
{
    MeteorInstance item=meteor.meteors[gl_InstanceID];
    vec3 relative=(item.model*vec4(a_Position,1)).xyz;
    viewPosition=mat3(camera.view)*relative;
    worldNormal=normalize(mat3(item.model)*a_Normal); // strictly uniform scale
    vertexColor=a_Color;
    presentation=item.presentation.xy;
    gl_Position=camera.proj*vec4(viewPosition,1);
}
