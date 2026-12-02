#ifndef ENDURANCE_COLOSSUS_NOISE_GLSL
#define ENDURANCE_COLOSSUS_NOISE_GLSL

// Scene-local copies of the engine's integer hash / Perlin / Simplex kernels.
// They intentionally do not include Asset/Shader/Noise: editing this authoring
// recipe must never change generated terrain or its shader variants.
uint colHash(uint value)
{
    value ^= value >> 16u; value *= 0x7feb352du;
    value ^= value >> 15u; value *= 0x846ca68bu;
    return value ^ (value >> 16u);
}
uint colHash2(ivec2 p,uint seed)
{ return colHash(uint(p.x)*0x9e3779b9u ^ uint(p.y)*0x85ebca6bu ^ seed); }
uint colHash3(ivec3 p,uint seed)
{ return colHash(uint(p.x)*0x9e3779b9u ^ uint(p.y)*0x85ebca6bu ^ uint(p.z)*0xc2b2ae35u ^ seed); }
float colRandom(uint value)
{ return float(colHash(value)>>8u)*(1.0/16777215.0); }
vec2 colFade(vec2 f)
{ return f*f*f*(f*(f*6.0-15.0)+10.0); }
float colGradient2(uint h,vec2 p)
{
    h &= 7u;
    float a=h<4u?p.x:p.y;
    float b=h<4u?p.y:p.x;
    return ((h&1u)==0u?a:-a)+((h&2u)==0u?b:-b);
}
float colPerlin2(vec2 p,uint seed)
{
    ivec2 i=ivec2(floor(p)); vec2 f=fract(p),u=colFade(f);
    return mix(mix(colGradient2(colHash2(i,seed),f),
                   colGradient2(colHash2(i+ivec2(1,0),seed),f-vec2(1,0)),u.x),
               mix(colGradient2(colHash2(i+ivec2(0,1),seed),f-vec2(0,1)),
                   colGradient2(colHash2(i+ivec2(1,1),seed),f-vec2(1,1)),u.x),u.y);
}
float colSimplexGradient(uint h,vec3 p)
{
    uint g=h%12u;
    float a=g<8u?p.x:p.y,b=g<4u?p.y:p.z;
    return ((g&1u)==0u?a:-a)+((g&2u)==0u?b:-b);
}
float colSimplex3(vec3 p,uint seed)
{
    ivec3 cell=ivec3(floor(p+(p.x+p.y+p.z)/3.0));
    vec3 d0=p-(vec3(cell)-float(cell.x+cell.y+cell.z)/6.0);
    ivec3 rank=ivec3(0);
    if(d0.x>=d0.y) ++rank.x; else ++rank.y;
    if(d0.x>=d0.z) ++rank.x; else ++rank.z;
    if(d0.y>=d0.z) ++rank.y; else ++rank.z;
    ivec3 a=ivec3(greaterThanEqual(rank,ivec3(2)));
    ivec3 b=ivec3(greaterThanEqual(rank,ivec3(1)));
    vec3 d1=d0-vec3(a)+1.0/6.0,d2=d0-vec3(b)+1.0/3.0,d3=d0-.5;
    vec4 attenuation=max(vec4(.6)-vec4(dot(d0,d0),dot(d1,d1),dot(d2,d2),dot(d3,d3)),0.0);
    attenuation*=attenuation; attenuation*=attenuation;
    return clamp(32.0*dot(attenuation,vec4(
        colSimplexGradient(colHash3(cell,seed),d0),
        colSimplexGradient(colHash3(cell+a,seed),d1),
        colSimplexGradient(colHash3(cell+b,seed),d2),
        colSimplexGradient(colHash3(cell+ivec3(1),seed),d3))),-1.0,1.0);
}
float colFbm2(vec2 p,uint seed,int octaves)
{
    const mat2 turn=mat2(.8,.6,-.6,.8);
    float amplitude=1.0,sum=0.0,weight=0.0;
    for(int octave=0;octave<8;++octave)
    {
        if(octave>=octaves) break;
        sum+=amplitude*colPerlin2(p,seed+uint(octave)*0x9e3779b9u);
        weight+=amplitude;
        p=turn*p*2.03+vec2(7.31,-4.17); amplitude*=.48;
    }
    return sum/max(weight,1e-6);
}
// Multifractal ridges retain the major ridgeline while adding progressively
// smaller connected ridges. This is separate from signed fBm erosion.
float colRidged2(vec2 p,uint seed,int octaves)
{
    const mat2 turn=mat2(.8,.6,-.6,.8);
    float amplitude=1.0,sum=0.0,weight=0.0,previous=1.0;
    for(int octave=0;octave<8;++octave)
    {
        if(octave>=octaves) break;
        float ridge=1.0-abs(colPerlin2(p,seed+uint(octave)*0x85ebca6bu));
        ridge=ridge*ridge;
        sum+=amplitude*ridge*previous; weight+=amplitude;
        previous=clamp(ridge*1.6,.25,1.0);
        p=turn*p*2.07+vec2(3.13,11.31); amplitude*=.51;
    }
    return sum/max(weight,1e-6);
}
float colFbm3(vec3 p,uint seed,int octaves,float voxelInNoiseSpace)
{
    const mat3 turn=mat3(0.0,.8,.6,-.8,.36,-.48,-.6,-.48,.64);
    float amplitude=1.0,sum=0.0,weight=0.0;
    for(int octave=0;octave<8;++octave)
    {
        if(octave>=octaves) break;
        float band=1.0-smoothstep(.20,.55,voxelInNoiseSpace);
        if(band<=0.0) break;
        sum+=amplitude*band*colSimplex3(p,seed+uint(octave)*0xc2b2ae35u);
        weight+=amplitude; amplitude*=.48;
        p=turn*p*2.01+vec3(3.11,-7.31,5.19); voxelInNoiseSpace*=2.01;
    }
    return sum/max(weight,1e-6);
}
// The difference between the two closest jittered cells provides an irregular
// fracture network. The field is continuous across cell ownership boundaries.
float colCellGap3(vec3 p,uint seed)
{
    ivec3 cell=ivec3(floor(p)); vec3 f=fract(p); vec2 best=vec2(100.0);
    for(int z=-1;z<=1;++z) for(int y=-1;y<=1;++y) for(int x=-1;x<=1;++x)
    {
        ivec3 offset=ivec3(x,y,z);
        uint h=colHash3(cell+offset,seed),g=colHash(h^0x68bc21ebu);
        vec3 jitter=.35+.30*vec3(h&65535u,h>>16u,g&65535u)/65535.0;
        vec3 delta=vec3(offset)+jitter-f; float distance=dot(delta,delta);
        best.y=min(best.y,max(best.x,distance)); best.x=min(best.x,distance);
    }
    return sqrt(best.y)-sqrt(best.x);
}
#endif
