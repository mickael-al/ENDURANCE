#version 450 core
#include "../../../../Asset/Shader/Atmosphere/sample.glsl"
in VS_OUT
{
    vec2 uv;
    vec3 worldPosition;
    float viewDepth;
    float cameraDistance;
    float strength;
    flat float seed;
    flat float diameter;
} fs_in;
layout(binding=0) uniform sampler2D uOpaqueDepth;
uniform vec2 uInvResolution;
uniform float uTime;
out vec4 o_FragColor;
float hash(vec2 p){return fract(sin(dot(p,vec2(127.1,311.7)))*43758.5453);}
float noise(vec2 p)
{
    vec2 i=floor(p),f=fract(p);f=f*f*(3.0-2.0*f);
    return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),f.x),f.y);
}
void main()
{
    float t=fs_in.uv.x,side=fs_in.uv.y;
    float animationTime=uTime*2.0;
    float n=noise(vec2(t*36.0-animationTime*7.0,side*3.0+fs_in.seed*11.0));
    float detail=noise(vec2(t*78.0-animationTime*12.0,side*7.0+fs_in.seed*19.0));
    float edge=1.0-smoothstep(.35,.99,abs(side)+(.5-n)*.34);
    float tendril=mix(.4,1.0,n)*mix(.7,1.0,detail);
    float core=exp(-side*side*15.0)*(1.0-smoothstep(.03,.5,t));
    float flame=pow(1.0-t,1.1)*edge*tendril;
    flame*=smoothstep(0.0,.018,t);
    if(t>.4)flame*=smoothstep(.20,.65,n+.12*sin(t*90.0-animationTime*12.0));
    // Crossed planes overlap; keep their summed light close to the old plume.
    float brightness=fs_in.strength*.72;
    float soft=1.0;
    ivec2 pixel=clamp(ivec2(gl_FragCoord.xy),ivec2(0),textureSize(uOpaqueDepth,0)-1);
    vec2 opaque=texelFetch(uOpaqueDepth,pixel,0).rg;
    if(opaque.y!=-2.0)soft=clamp((-opaque.x-fs_in.viewDepth)/max(fs_in.diameter*.06,1.0),0.0,1.0);
    vec3 ember=mix(vec3(2.6,.65,.045),vec3(.75,.055,.008),smoothstep(.15,1.0,t));
    vec3 radiance=(ember*flame+vec3(4.0,2.7,1.45)*core*flame)*brightness*soft;
    if(max(radiance.r,max(radiance.g,radiance.b))<.0005)discard;
    vec3 scattering,transmission;
    geAtmSample(gl_FragCoord.xy*uInvResolution,fs_in.cameraDistance,scattering,transmission);
    o_FragColor=vec4(radiance*transmission,0);
}
