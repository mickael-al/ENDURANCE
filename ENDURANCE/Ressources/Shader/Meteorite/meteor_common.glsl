struct MeteorEffectRecord
{
    vec4 positionAge;
    vec4 directionLife;
    vec4 windDiameter;
    vec4 velocityStrength;
    uvec4 seedKind;
};
layout(std430,binding=0) readonly buffer UniformBufferCamera
{ vec3 camPos; mat4 view; mat4 invView; mat4 proj; } ubc;
layout(std430,binding=6) readonly buffer MeteorEffects { MeteorEffectRecord records[]; };
uniform vec3 uWorldOrigin;
uniform vec2 uInvResolution;
uniform float uTime;
uint meteorHash(uint value)
{
    value^=value>>16;value*=0x7feb352du;value^=value>>15;value*=0x846ca68bu;return value^(value>>16);
}
float meteorRandom(inout uint seed)
{seed=meteorHash(seed+0x9e3779b9u);return float(seed>>8)*(1.0/16777216.0);}
vec3 meteorUnit(vec3 value,vec3 fallback)
{return dot(value,value)>1e-10?normalize(value):fallback;}
