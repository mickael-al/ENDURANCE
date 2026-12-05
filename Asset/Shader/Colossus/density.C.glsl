#version 450 core
#include "field.glsl"
layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
layout(r32f,binding=0) writeonly uniform image3D uDensityOut;
layout(binding=1) uniform sampler2D uColumns;
uniform uint uResolution,uZStart,uZCount;
uniform vec3 uBoundsMin,uBoundsMax;
void main()
{
    uvec3 q=gl_GlobalInvocationID;
    if(q.z>=uZCount) return;
    q.z+=uZStart;
    if(any(greaterThanEqual(q,uvec3(uResolution)))) return;
    vec3 p=mix(uBoundsMin,uBoundsMax,vec3(q)/float(uResolution-1u));
    vec4 column=texelFetch(uColumns,ivec2(q.xz),0);
    float density=colossusDensity(p,column);
    float epsilon=length(uBoundsMax-uBoundsMin)/float(uResolution)*0.00001;
    // Exact grid-corner zeroes otherwise create coincident edge intersections.
    if(abs(density)<epsilon) density=density<0.0?-epsilon:epsilon;
    // The padded authoring box must always close the extracted surface.
    if(any(equal(q,uvec3(0u))) || any(equal(q,uvec3(uResolution-1u)))) density=-max(abs(density),epsilon);
    imageStore(uDensityOut,ivec3(q),vec4(density));
}
