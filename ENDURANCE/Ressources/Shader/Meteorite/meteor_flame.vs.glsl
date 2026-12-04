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
} vs_out;
void main()
{
    const int segments=24;
    const int strands=4;
    int strand=gl_InstanceID%strands;
    MeteorEffectRecord head=records[gl_InstanceID/strands];
    const vec2 corners[6]=vec2[6](vec2(0,-1),vec2(1,-1),vec2(0,1),vec2(0,1),vec2(1,-1),vec2(1,1));
    vec2 corner=corners[gl_VertexID%6];
    float t=(float(gl_VertexID/6)+corner.x)/float(segments);
    float diameter=head.windDiameter.w,speed=head.directionLife.w;
    uint seed=meteorHash(head.seedKind.x);
    float angle=meteorRandom(seed)*6.28318530718;
    uint strandSeed=meteorHash(seed+uint(strand)*8713u);
    float variation=meteorRandom(strandSeed);
    float animationTime=uTime*2.0;
    vec3 direction=head.directionLife.xyz;
    vec3 right=meteorUnit(cross(direction,abs(direction.y)<.9?vec3(0,1,0):vec3(1,0,0)),vec3(1,0,0));
    vec3 up=cross(direction,right);
    float tailLength=clamp(diameter*5.0+speed*.45,110.0,5600.0);
    float plume=pow(t,.75);
    vec3 wobble=right*sin(t*19.0-animationTime*5.0+angle)+up*cos(t*25.0-animationTime*6.0+angle);
    // Start inside the rock so its opaque surface hides the leading quad edges.
    vec3 centre=head.positionAge.xyz+direction*(diameter*.15-tailLength*t);
    centre+=wobble*diameter*.10*plume;
    // Four crossed planes at 0, pi/4, pi/2 and 3pi/4 share one centreline.
    // Their frame follows the flight direction, never the observing camera.
    float planeAngle=angle+float(strand)*.7853981633974483;
    vec3 widthAxis=right*cos(planeAngle)+up*sin(planeAngle);
    float width=diameter*.55*pow(1.0-t,1.15)*smoothstep(0.0,.035,t);
    width*=1.0+.12*sin(t*35.0-animationTime*9.0+angle);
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
    vs_out.seed=variation;vs_out.diameter=diameter;
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
