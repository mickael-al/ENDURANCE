#version 450 core
#include "../../../../Asset/Shader/Atmosphere/sample.glsl"
in VS_OUT
{
    vec2 uv;
    vec4 color;
    vec3 worldPosition;
    float viewDepth;
    float cameraDistance;
    flat float variation;
    flat float softDistance;
    flat uint kind;
} fs_in;
layout(binding=0) uniform sampler2D uOpaqueDepth;
uniform vec2 uInvResolution;
uniform int uPass;
out vec4 o_FragColor;
float hash(vec2 p){return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453);}
float noise(vec2 p)
{
    vec2 i=floor(p),f=fract(p);f=f*f*(3.0-2.0*f);
    return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x),f.y);
}
void main()
{
    vec2 p=fs_in.uv;
    float r=length(p);if(r>=1.0)discard;
    float coverage;
    if(fs_in.kind==1u)
        {
        float n=noise(p*10.0+fs_in.variation*7.0);
        // Squaring explicitly also handles the negative side of the ring.
        float ringDistance=(r-.78+(n-.5)*.10)/.12;
        coverage=exp(-ringDistance*ringDistance)*(1.0-smoothstep(.91,1.0,r))*mix(.2,1.0,n);
    }
    else if(fs_in.kind==4u)
    {
        float n=noise(p*9.0+fs_in.variation*7.0);
        float ringDistance=(r-.78+(n-.5)*.045)/.16;
        coverage=exp(-ringDistance*ringDistance)*(1.0-smoothstep(.92,1.0,r))*mix(.55,1.0,n);
    }
    else if(fs_in.kind==2u)
        {
        float n=noise(p*4.5+fs_in.variation*19.0);
        coverage=exp(-dot(p,p)*3.0)*(1.0-smoothstep(.55,.98,r+(n-.5)*.15))*mix(.65,1.0,n);
    }
    else if(fs_in.kind==3u)
        coverage=exp(-dot(p,p)*8.0)*(1.0-r);
    else
    {
        float n=noise(p*3.5+fs_in.variation*19.0)*.7+noise(p*8.0+fs_in.variation*31.0)*.3;
        float edge=1.0-smoothstep(.45,.99,r+(n-.5)*.24);
        coverage=edge*mix(.4,1.0,n)*(1.0-r*r);
    }
    float alpha=fs_in.color.a*coverage;
    ivec2 pixel=clamp(ivec2(gl_FragCoord.xy),ivec2(0),textureSize(uOpaqueDepth,0)-1);
    vec2 opaque=texelFetch(uOpaqueDepth,pixel,0).rg;
    if(opaque.y!=-2.0)alpha*=clamp((-opaque.x-fs_in.viewDepth)/max(fs_in.softDistance,.1),0.0,1.0);
    if(alpha<.0001)discard;
    if(uPass!=0)
    {
        vec3 scattering,transmission;
        geAtmSample(gl_FragCoord.xy*uInvResolution,fs_in.cameraDistance,scattering,transmission);
        o_FragColor=vec4(fs_in.color.rgb*alpha*transmission,0);
    }
    else
    {
        float daylight=uAtmosphereActive?mix(.22,1.0,smoothstep(-.12,.22,geAtmSunDirection.y)*step(.5,geAtmSunDirection.w)):1.0;
        // Use the already camera-relative metric depth. Reconstructing a
        // float world position and subtracting a distant origin loses detail.
        vec3 scattering,transmission;
        geAtmSample(gl_FragCoord.xy*uInvResolution,fs_in.cameraDistance,scattering,transmission);
        vec3 color=max(fs_in.color.rgb*daylight,vec3(0))*transmission;
        if(uAtmosphereActive)color+=geAtmSaturate(scattering,geAtmArt.y);
        o_FragColor=vec4(color,clamp(alpha,0.0,.8));
    }
}
