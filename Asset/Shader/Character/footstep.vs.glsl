#version 450 core
layout(std430,binding=0) readonly buffer UniformBufferCamera
{ vec3 camPos; mat4 view; mat4 invView; mat4 proj; } ubc;
layout(std430,binding=6) readonly buffer FootstepSettings { float data[]; } particle;
layout(std430,binding=7) readonly buffer InstanceGroup { uint data[]; } instance;
uniform uvec2 u_count;
uniform vec2 uFootstepInvResolution;
out VS_OUT
{
    vec2 uv;
    vec4 color;
    vec3 worldPosition;
    float viewDepth;
    flat float variation;
    flat uint grain;
    flat float softDistance;
} vs_out;

uint hash(uint value)
{
    value^=value>>16; value*=0x7feb352du;
    value^=value>>15; value*=0x846ca68bu;
    return value^(value>>16);
}
float rand(inout uint seed)
{ seed=hash(seed+0x9e3779b9u); return float(seed>>8)*(1.0/16777216.0); }
#include "../particle_cone.glsl"
vec3 read3(uint offset)
{ return vec3(particle.data[offset],particle.data[offset+1u],particle.data[offset+2u]); }

void main()
{
    gl_Position=vec4(2,2,2,1);
    vs_out.uv=vec2(0); vs_out.color=vec4(0); vs_out.worldPosition=vec3(0);
    vs_out.viewDepth=0; vs_out.variation=0; vs_out.grain=0u; vs_out.softDistance=.08;
    uint id=uint(gl_VertexID)/3u;
    if(id>=u_count.x) return;
    uint group=instance.data[u_count.y+uint(gl_InstanceID)];
    uint sid=instance.data[group];
    float age=particle.data[sid+3u],life=particle.data[sid+7u];
    uint billows=floatBitsToUint(particle.data[sid+25u]);
    uint grains=floatBitsToUint(particle.data[sid+26u]);
    uint grainStart=floatBitsToUint(particle.data[sid+27u]);
    bool grain=id>=grainStart;
    if(age<0.0 || life<=0.0 || (grain?id-grainStart>=grains:id>=billows)) return;
    float duration=life*(grain?.35:1.0);
    if(age>=duration) return;
    float opacity=particle.data[sid+11u];
    float startRadius=particle.data[sid+20u],endRadius=particle.data[sid+21u];
    if(opacity<=0.0 || startRadius<=0.0 || endRadius<=0.0) return;
    float phase=clamp(age/duration,0.0,1.0);
    float worldScale=max(particle.data[sid+23u]*.5,.1);
    float motionAge=age/max(particle.data[sid+39u],.25);
    uint seed=hash(floatBitsToUint(particle.data[sid+24u])^hash(id+1u));
    float variation=rand(seed),angle=rand(seed)*6.28318530718;
    float initialOffset=sqrt(rand(seed)),turn=rand(seed)*6.28318530718;
    vec3 normal=normalize(read3(sid+4u));
    vec3 reference=abs(normal.y)<.95?vec3(0,1,0):vec3(1,0,0);
    vec3 tangent=normalize(cross(reference,normal));
    vec3 bitangent=cross(normal,tangent);
    vec3 radial=tangent*cos(angle)+bitangent*sin(angle);
    float lift=particle.data[sid+19u];
    vec3 coneAxis=read3(sid+28u);
    float coneAngle=particle.data[sid+31u];
    vec3 launchDirection=randomDirectionInCone(seed,coneAxis,coneAngle);
    float launchSpeed=mix(particle.data[sid+32u],particle.data[sid+33u],rand(seed));
    float drag=max(particle.data[sid+34u],.01);
    float turbulence=particle.data[sid+35u];
    vec3 local=radial*initialOffset*startRadius*.8;
    float radius,alpha;
    if(grain)
    {
        // Coarse grains retain more launch momentum and return to the surface.
        float grainDrag=drag*.25;
        local+=launchDirection*launchSpeed*1.2*(1.0-exp(-grainDrag*age))/grainDrag;
        local+=normal*(.012-2.4*motionAge*motionAge)*worldScale;
        float sizeMultiplier=particle.data[sid+23u];
        radius=clamp(startRadius*mix(.12,.25,variation),.002*sizeMultiplier,.018*sizeMultiplier)*(1.0-.3*phase);
        alpha=opacity*.85*(1.0-smoothstep(.15,1.0,phase));
    }
    else
    {
        float expansion=1.0-pow(1.0-phase,2.0);
        radius=mix(startRadius,endRadius,expansion)*mix(.65,1.0,variation);
        // Integrate a real launch velocity under drag. The centre travels
        // independently of sprite expansion, then ambient air takes over.
        float launchIntegral=(1.0-exp(-drag*age))/drag;
        local+=launchDirection*launchSpeed*launchIntegral;
        local+=normal*(.012*worldScale+lift*.3*age);
        // Broad individual eddies, continuous from birth. Seeded phases and
        // frequencies separate neighbouring billows without noisy pixel work.
        float curlAge=motionAge*mix(1.6,2.8,variation);
        float curlWeight=turbulence*(1.0-exp(-2.0*motionAge));
        local+=tangent*(sin(turn+curlAge)-sin(turn))*curlWeight;
        local+=bitangent*(cos(angle+curlAge*.73)-cos(angle))*curlWeight;
        local+=normal*sin(curlAge+turn)*curlWeight*.22*phase;
        alpha=opacity*mix(.65,1.0,variation)*mix(.16,1.0,smoothstep(0.0,.12,phase))
            *pow(1.0-phase,1.7);
    }
    // The compact burst integrates live air once on the CPU for all its
    // particles; changing wind bends existing clouds without moving anchors.
    local+=read3(sid+36u)*mix(.8,1.2,variation)*(grain?.35:1.0);
    local+=read3(sid+12u)*age;
    local+=normal*max(.008*worldScale-dot(local,normal),0.0);
    vec3 anchor=read3(sid);
    // Differentiate/rasterize local positions before adding a distant world
    // origin. Even close billows remain stable at multi-kilometre coordinates.
    vec3 viewCenter=(ubc.view*vec4(anchor,1)).xyz+mat3(ubc.view)*local;
    float depth=-viewCenter.z;
    float pixelSize=max(depth,0.0)*2.0*uFootstepInvResolution.y/max(abs(ubc.proj[1][1]),.001);
    float rasterRadius=max(radius,pixelSize*.6);
    alpha*=radius*radius/(rasterRadius*rasterRadius);
    alpha*=smoothstep(.06,max(.22,radius*1.4),length(viewCenter));
    const vec2 corners[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));
    vec2 corner=corners[uint(gl_VertexID)%3u];
    float rotation=turn+phase*(variation-.5)*.45;
    mat2 rotate=mat2(cos(rotation),sin(rotation),-sin(rotation),cos(rotation));
    vec2 offset=rotate*corner*rasterRadius;
    vec3 viewPosition=viewCenter+vec3(offset,0);
    vs_out.uv=corner*.5+.5;
    vs_out.color=vec4(read3(sid+16u),clamp(alpha,0.0,1.0));
    vs_out.worldPosition=anchor+local+mat3(ubc.invView)*vec3(offset,0);
    vs_out.viewDepth=-viewPosition.z;
    vs_out.variation=variation;
    vs_out.grain=grain?1u:0u;
    vs_out.softDistance=.08*worldScale;
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
