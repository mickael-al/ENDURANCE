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
} vs_out;

uint hash(uint value)
{
    value^=value>>16; value*=0x7feb352du;
    value^=value>>15; value*=0x846ca68bu;
    return value^(value>>16);
}
float random(inout uint seed)
{ seed=hash(seed+0x9e3779b9u); return float(seed>>8)*(1.0/16777216.0); }
vec3 read3(uint offset)
{ return vec3(particle.data[offset],particle.data[offset+1u],particle.data[offset+2u]); }

void main()
{
    gl_Position=vec4(2,2,2,1);
    vs_out.uv=vec2(0); vs_out.color=vec4(0); vs_out.worldPosition=vec3(0);
    vs_out.viewDepth=0; vs_out.variation=0; vs_out.grain=0u;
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
    uint seed=hash(floatBitsToUint(particle.data[sid+24u])^hash(id+1u));
    float variation=random(seed),angle=random(seed)*6.28318530718;
    float initialOffset=sqrt(random(seed)),turn=random(seed)*6.28318530718;
    vec3 normal=normalize(read3(sid+4u));
    vec3 reference=abs(normal.y)<.95?vec3(0,1,0):vec3(1,0,0);
    vec3 tangent=normalize(cross(reference,normal));
    vec3 bitangent=cross(normal,tangent);
    vec3 radial=tangent*cos(angle)+bitangent*sin(angle);
    float spread=particle.data[sid+15u],lift=particle.data[sid+19u];
    float strength=particle.data[sid+22u];
    vec3 local=radial*initialOffset*startRadius*.8;
    float radius,alpha;
    if(grain)
    {
        local+=radial*spread*strength*mix(.6,1.5,variation)*age;
        local+=normal*(.012+lift*strength*mix(.7,1.6,variation)*age-1.6*age*age);
        float sizeMultiplier=particle.data[sid+23u];
        radius=clamp(startRadius*mix(.12,.25,variation),.002*sizeMultiplier,.018*sizeMultiplier)*(1.0-.3*phase);
        alpha=opacity*.85*(1.0-smoothstep(.15,1.0,phase));
    }
    else
    {
        float expansion=1.0-pow(1.0-phase,2.0);
        radius=mix(startRadius,endRadius,expansion)*mix(.65,1.0,variation);
        local+=radial*spread*strength*(1.0-exp(-4.0*age))*.25;
        local+=normal*(.012+lift*strength*(1.0-exp(-2.0*age))*.5);
        // Broad, slowly evolving billows; no per-pixel stochastic grain.
        local+=tangent*sin(phase*2.4+turn)*radius*.09*phase;
        alpha=opacity*mix(.65,1.0,variation)*mix(.16,1.0,smoothstep(0.0,.12,phase))
            *pow(1.0-phase,1.7);
    }
    // Air starts influencing the dust gradually; support velocity is inherited
    // at birth, independent of any later actor or emitter displacement.
    local+=read3(sid+8u)*.18*(age-(1.0-exp(-1.5*age))/1.5);
    local+=read3(sid+12u)*age;
    local+=normal*max(.008-dot(local,normal),0.0);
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
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
