#version 450
#include "../Geometry/gbuffer_position.glsl"
#include "../Geometry/gbuffer_geometry.glsl"
#ifdef GE_CAMERA_RELATIVE
#include "../Geometry/relative_material.glsl"
#endif

struct Material {
    vec4 albedo; vec2 offset; vec2 tiling;
    float metallic; float roughness; float normal; float ao; float emission;
};
layout(std430,binding=2) readonly buffer Materials { Material materials[]; } surface;
layout(location=0) in vec3 localPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec3 viewPosition;
layout(location=3) flat in int materialIndex;
layout(location=0) out vec2 gPosition;
layout(location=1) out vec3 gNormal;
layout(location=2) out vec4 gColor;
layout(location=3) out vec3 gOther;

// Cheap, fixed-cost tonal strata in bind space: no per-frame texture traffic,
// no swimming as the creature moves, and no giant-world float coordinates.
float rockNoise(vec3 p)
{
    vec3 i=floor(p),f=fract(p); f=f*f*(3.0-2.0*f);
    vec4 n=sin(vec4(dot(i,vec3(127.1,311.7,74.7)))+vec4(0,127.1,311.7,438.8))*43758.5453;
    vec4 a=fract(n);
    vec4 b=fract(sin(vec4(dot(i,vec3(127.1,311.7,74.7))+74.7)+vec4(0,127.1,311.7,438.8))*43758.5453);
    return mix(mix(mix(a.x,a.y,f.x),mix(a.z,a.w,f.x),f.y),
               mix(mix(b.x,b.y,f.x),mix(b.z,b.w,f.x),f.y),f.z);
}
void main()
{
    Material material=surface.materials[materialIndex];
    vec3 p=localPosition;
    float broad=rockNoise(p*18.0);
    float strata=0.5+0.5*sin(p.y*260.0+broad*4.0);
    // Fade subpixel strata instead of temporal sparkle on distant LODs.
    float footprint=max(length(dFdx(p)),length(dFdy(p)));
    strata=mix(strata,0.5,smoothstep(0.003,0.02,footprint));
    float tone=0.83+0.30*broad+0.10*(strata-0.5);
    gNormal=normalize(worldNormal);
    gColor=vec4(clamp(material.albedo.rgb*tone,0.0,1.0),1.0);
#ifdef GE_CAMERA_RELATIVE
    gColor.a=GE_CAMERA_RELATIVE_MATERIAL;
#endif
    gOther=vec3(0.0,clamp(material.roughness,0.5,1.0),1.0);
    gPosition=geGBufferPackPosition(viewPosition,geGBufferGeometryTag(dFdx(viewPosition),dFdy(viewPosition)));
}
