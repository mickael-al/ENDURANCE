#version 450 core
#include "meteor_common.glsl"
out VS_OUT
{
    vec2 uv;
    vec3 worldPosition;
    float viewDepth;
    float cameraDistance;
    float strength;
    flat float seed;
    flat float diameter;
    flat float strand;
} vs_out;
void main()
{
    const int segments=24;
    int strand=gl_InstanceID%5;
    MeteorEffectRecord head=records[gl_InstanceID/5];
    const vec2 corners[6]=vec2[6](vec2(0,-1),vec2(1,-1),vec2(0,1),vec2(0,1),vec2(1,-1),vec2(1,1));
    vec2 corner=corners[gl_VertexID%6];
    float t=(float(gl_VertexID/6)+corner.x)/float(segments);
    float diameter=head.windDiameter.w,speed=head.directionLife.w;
    uint seed=meteorHash(head.seedKind.x+uint(strand)*8713u);
    float variation=meteorRandom(seed),angle=meteorRandom(seed)*6.28318530718;
    vec3 direction=head.directionLife.xyz;
    vec3 right=meteorUnit(cross(direction,abs(direction.y)<.9?vec3(0,1,0):vec3(1,0,0)),vec3(1,0,0));
    vec3 up=cross(direction,right);
    float tailLength=clamp(diameter*5.0+speed*.45,110.0,2800.0)*mix(.65,1.0,variation);
    if(strand==0)tailLength=clamp(diameter*5.0+speed*.45,110.0,2800.0);
    float plume=pow(t,.75);
    vec3 wobble=right*sin(t*19.0-uTime*5.0+angle)+up*cos(t*25.0-uTime*6.0+angle);
    vec3 centre=head.positionAge.xyz+direction*(diameter*.55-tailLength*t);
    centre+=wobble*diameter*.10*plume;
    if(strand>0)centre+=(right*cos(angle)+up*sin(angle))*diameter*.24*smoothstep(0.0,.1,t)*(1.0-t);
    vec3 widthAxis=meteorUnit(cross(direction,-centre),right);
    float width=diameter*(strand==0?.58:.22)*pow(1.0-t,1.15)*smoothstep(0.0,.035,t);
    width*=1.0+.12*sin(t*35.0-uTime*9.0+angle);
    vec3 viewCentre=mat3(ubc.view)*centre;
    float pixelRadius=max(-viewCentre.z,0.0)*uInvResolution.y/max(abs(ubc.proj[1][1]),.001);
    float rasterWidth=max(width,pixelRadius*.65);
    vec3 relative=centre+widthAxis*corner.y*rasterWidth;
    vec3 viewPosition=mat3(ubc.view)*relative;
    vs_out.uv=vec2(t,corner.y);
    vs_out.worldPosition=uWorldOrigin+relative;
    vs_out.viewDepth=-viewPosition.z;
    vs_out.cameraDistance=length(relative);
    vs_out.strength=head.velocityStrength.w*width/max(rasterWidth,.001);
    vs_out.seed=variation;vs_out.diameter=diameter;vs_out.strand=float(strand);
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
