#version 450 core
// Isolated adaptation of terrain's regular marching-cubes count/emit tile.
// This file and its lookup table do not use terrain fields, LOD transitions,
// climate, descriptors, object placement, or resident chunk storage.
#ifndef EMIT_PASS
#define EMIT_PASS 0
#endif
layout(local_size_x=8,local_size_y=4,local_size_z=4) in;
layout(binding=0) uniform sampler3D uDensity;
layout(std430,binding=0) readonly buffer LookupTables { uint tables[]; };
layout(std430,binding=1) buffer GroupMetadata { uint groups[]; };
#if EMIT_PASS
layout(std430,binding=2) writeonly buffer MeshOutput { uint vertices[]; };
layout(std430,binding=3) buffer OverflowFlag { uint overflow; };
#endif
uniform uint uResolution,uFieldResolution,uGroupFirst,uGroupCount,uOutputFirst,uVertexCapacity;
uniform uvec3 uGroupDimensions;
uniform vec3 uBoundsMin,uBoundsMax;
#if EMIT_PASS
const uint TW=11u,TH=7u,TP=77u,TS=539u;
const int BORDER=1;
shared float tile[539];
#else
const uint TW=9u,TH=5u,TP=45u,TS=225u;
const int BORDER=0;
shared float tile[225];
#endif
shared uint scan[128];
ivec3 corner(uint i) { return ivec3(int(i&1u),int((i>>1u)&1u),int((i>>2u)&1u)); }
uint cornerOffset(uint i) { return (i&1u)+((i>>1u)&1u)*TW+((i>>2u)&1u)*TP; }
float densityAt(ivec3 p)
{
    // All LODs span the same physical box; 256 is not a truncated 512 grid.
    if(uResolution==uFieldResolution)
        return texelFetch(uDensity,clamp(p,ivec3(0),ivec3(uResolution-1u)),0).r;
    precise vec3 samplePosition=clamp(vec3(p)/float(uResolution-1u),0.0,1.0)*float(uFieldResolution-1u);
    precise vec3 coordinate=(samplePosition+vec3(0.5))/float(uFieldResolution);
    return textureLod(uDensity,coordinate,0.0).r;
}
#if EMIT_PASS
vec3 gradient(uint i)
{
    return vec3(tile[i+1u]-tile[i-1u],tile[i+TW]-tile[i-TW],tile[i+TP]-tile[i-TP])/
        (uBoundsMax-uBoundsMin);
}
uint packNormal(vec3 n)
{
    n/=max(abs(n.x)+abs(n.y)+abs(n.z),1e-20);
    vec2 oct=n.xy;
    if(n.z<0.0) oct=(1.0-abs(oct.yx))*vec2(oct.x>=0.0?1.0:-1.0,oct.y>=0.0?1.0:-1.0);
    return packSnorm2x16(oct);
}
#endif
void main()
{
    uint batchGroup=gl_WorkGroupID.x;
    if(batchGroup>=uGroupCount) return;
    uint group=uGroupFirst+batchGroup;
#if EMIT_PASS
    if(groups[group]==groups[group+1u]) return;
#endif
    uint lane=gl_LocalInvocationIndex;
    uvec3 groupCoord=uvec3(group%uGroupDimensions.x,
        (group/uGroupDimensions.x)%uGroupDimensions.y,
        group/(uGroupDimensions.x*uGroupDimensions.y));
    ivec3 origin=ivec3(groupCoord)*ivec3(8,4,4);
    for(uint i=lane;i<TS;i+=128u)
    {
        ivec3 p=ivec3(int(i%TW),int((i/TW)%TH),int(i/TP))-ivec3(BORDER);
        tile[i]=densityAt(origin+p);
    }
    barrier();
    ivec3 cell=origin+ivec3(gl_LocalInvocationID);
    bool cellActive=all(lessThan(cell,ivec3(uResolution-1u)));
    uvec3 local=gl_LocalInvocationID+uvec3(BORDER);
    uint base=local.x+local.y*TW+local.z*TP;
    float values[8]; uint cellCase=0u;
    for(uint c=0u;c<8u;++c)
    {
        values[c]=tile[base+cornerOffset(c)];
        if(values[c]>0.0) cellCase|=1u<<c;
    }
    uint count=cellActive?tables[cellCase*5u]:0u;
    scan[lane]=count; barrier();
#if EMIT_PASS
    for(uint stride=1u;stride<128u;stride<<=1u)
    {
        uint addend=lane>=stride?scan[lane-stride]:0u;
        barrier(); scan[lane]+=addend; barrier();
    }
    // Count and emit are independently compiled programs. Reject both over-
    // and under-emission instead of ever publishing stale output-page bytes.
    if(scan[127]!=groups[group+1u]-groups[group])
    { if(lane==0u) atomicOr(overflow,2u); return; }
    uint first=groups[group]-uOutputFirst+scan[lane]-count;
    for(uint i=0u;i<count;++i)
    {
        uint word=tables[cellCase*5u+1u+i/4u];
        uint edge=(word>>((i%4u)*8u))&255u;
        uint ia=(edge>>4u)&15u,ib=edge&15u;
        // Canonical endpoint order makes shared-edge positions bit identical.
        if(ia>ib) { uint temporary=ia;ia=ib;ib=temporary; }
        ivec3 a=cell+corner(ia),b=cell+corner(ib);
        float divisor=values[ia]-values[ib];
        // Preserve distinct edge vertices near a grid corner at 512 samples.
        // 2^-12 is eight float ULPs near lattice coordinate 511; displacing an
        // intersection by at most 0.0244% of one voxel prevents zero-area faces
        // after float coordinate conversion without changing case topology.
        const float minimumFraction=1.0/4096.0;
        float t=abs(divisor)>1e-30?clamp(values[ia]/divisor,minimumFraction,1.0-minimumFraction):0.5;
        precise vec3 coordinate=vec3(a)+(vec3(b)-vec3(a))*t;
        vec3 p=mix(uBoundsMin,uBoundsMax,coordinate/float(uResolution-1u));
        vec3 n=-(gradient(base+cornerOffset(ia))*(1.0-t)+gradient(base+cornerOffset(ib))*t);
        float n2=dot(n,n); n=n2>1e-20?n*inversesqrt(n2):vec3(0,1,0);
        uint axis=(ia^ib)==1u?0u:((ia^ib)==2u?1u:2u);
        uint key=3u*(uint(a.x)+uResolution*(uint(a.y)+uResolution*uint(a.z)))+axis;
        uint destination=first+i;
        if(destination>=uVertexCapacity) { atomicOr(overflow,1u); continue; }
        uint offset=destination*5u;
        vertices[offset]=floatBitsToUint(p.x);vertices[offset+1u]=floatBitsToUint(p.y);
        vertices[offset+2u]=floatBitsToUint(p.z);vertices[offset+3u]=packNormal(n);vertices[offset+4u]=key;
    }
#else
    for(uint stride=64u;stride>0u;stride>>=1u)
    { if(lane<stride) scan[lane]+=scan[lane+stride]; barrier(); }
    if(lane==0u) groups[group]=scan[0];
#endif
}
