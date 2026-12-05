#version 450 core
#include "../Atmosphere/sample.glsl"
in VS_OUT
{
    vec2 uv;
    vec4 color;
    vec3 worldPosition;
    float viewDepth;
    flat float variation;
    flat uint grain;
    flat float softDistance;
} fs_in;
layout(binding=0) uniform sampler2D uFootstepOpaqueDepth;
uniform vec2 uFootstepInvResolution;
layout(location=0) out vec4 o_FragColor;
void main()
{
    vec2 p=fs_in.uv*2.0-1.0;
    float aa=max(max(fwidth(p.x),fwidth(p.y))*.65,.002);
    if(any(lessThan(fs_in.uv,vec2(0))) || any(greaterThan(fs_in.uv,vec2(1)))) discard;
    float support=max(0.0,1.0-dot(p,p));
    float coverage;
    if(fs_in.grain!=0u)
    {
        float polygon=max(abs(p.x)*.9+abs(p.y)*.55,abs(p.y)*.96-.14*p.x);
        coverage=(1.0-smoothstep(.5-aa,.85+aa,polygon))*support*support;
    }
    else
    {
        vec2 a=(p-vec2(-.18+.16*fs_in.variation,.08))*vec2(1.3,1.7);
        vec2 b=(p+vec2(.23,-.13))*vec2(1.6,1.3);
        float first=max(0.0,1.0-dot(a,a)),second=max(0.0,1.0-dot(b,b));
        coverage=support*support*support*(.38+.40*first*first+.22*second*second);
    }
    float alpha=fs_in.color.a*coverage;
    if(alpha<.0001) discard;
    ivec2 pixel=clamp(ivec2(gl_FragCoord.xy),ivec2(0),textureSize(uFootstepOpaqueDepth,0)-1);
    vec2 opaque=texelFetch(uFootstepOpaqueDepth,pixel,0).rg;
    float soft=opaque.y==-2.0?1.0:clamp((-opaque.x-fs_in.viewDepth)/max(fs_in.softDistance,.008),0.0,1.0);
    alpha*=soft;
    if(alpha<.0001) discard;
    float daylight=uAtmosphereActive
        ? mix(.10,1.0,smoothstep(-.12,.22,geAtmSunDirection.y)*step(.5,geAtmSunDirection.w)) : 1.0;
    vec3 illumination=mix(vec3(.16,.21,.30),vec3(1),daylight);
    vec3 color=geAtmComposite(fs_in.color.rgb*illumination,fs_in.worldPosition,
        gl_FragCoord.xy*uFootstepInvResolution);
    o_FragColor=vec4(color,alpha);
}
