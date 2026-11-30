#version 450 core
#include "../../../../Asset/Shader/Atmosphere/sample.glsl"

in VS_OUT
{
    float side;
    float envelope;
    float widthCoverage;
    vec3 worldPosition;
    vec3 centerPosition;
    float viewDepth;
    float cameraDistance;
    flat float connected;
} fs_in;
layout(binding=0) uniform sampler2D uEnvironmentOpaqueDepth;
uniform vec2 uEnvironmentInvResolution;
uniform vec4 uTrailSettings;
out vec4 o_FragColor;

void main()
{
    if(fs_in.connected<.5 || fs_in.envelope<.0001) discard;
    float side=fs_in.side;
    float footprint=max(fwidth(side)*.35,.001);
    float sigma=sqrt(.11*.11+footprint*footprint);
    float core=exp(-.5*side*side/(sigma*sigma))*.11/sigma;
    float halo=exp(-side*side*4.0);
    float edge=1.0-smoothstep(.72,1.0,abs(side));
    float opacity=fs_in.envelope*fs_in.widthCoverage*edge;
    // Read the separate compact opaque view-depth, never the depth attachment
    // being used by this draw. The hardware depth test also rejects occlusion.
    ivec2 pixel=clamp(ivec2(gl_FragCoord.xy),ivec2(0),textureSize(uEnvironmentOpaqueDepth,0)-1);
    vec2 opaque=texelFetch(uEnvironmentOpaqueDepth,pixel,0).rg;
    opacity*=opaque.y==-2.0?1.0:clamp((-opaque.x-fs_in.viewDepth)/.22,0.0,1.0);
    if(opacity<.0001) discard;
    vec3 radiance=uTrailSettings.w*(vec3(.08,1.0,.30)*halo*.20
        +vec3(.62,1.0,.48)*core*1.8)*opacity;
    // Emission is independent of daylight. Only atmospheric transmission
    // attenuates added light; adding scattering here would count fog twice.
    vec3 scattering,transmission;
    geAtmSample(gl_FragCoord.xy*uEnvironmentInvResolution,fs_in.cameraDistance,scattering,transmission);
    o_FragColor=vec4(radiance*transmission,0.0);
}
