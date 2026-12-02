#version 450 core
#include "field.glsl"
layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
layout(rgba32f,binding=0) writeonly uniform image2D uColumnsOut;
uniform uint uResolution;
uniform vec3 uBoundsMin,uBoundsMax;
void main()
{
    uvec2 q=gl_GlobalInvocationID.xy;
    if(any(greaterThanEqual(q,uvec2(uResolution)))) return;
    vec2 p=mix(uBoundsMin.xz,uBoundsMax.xz,vec2(q)/float(uResolution-1u));
    imageStore(uColumnsOut,ivec2(q),colossusColumn(p));
}
