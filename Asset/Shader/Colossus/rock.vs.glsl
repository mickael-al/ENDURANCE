#version 450
#include "../Geometry/camera_relative.glsl"

layout(std430,binding=0) readonly buffer Camera { vec3 camPos; mat4 view; mat4 invView; mat4 proj; } camera;
struct Object { mat4 model; int material; };
layout(std430,binding=1) readonly buffer Objects { Object objects[]; } scene;
layout(std430,binding=4) readonly buffer Bones { mat4 matrices[]; } bones;
layout(std430,binding=5) readonly buffer BoneOffset { uint offset; } skeleton;
uniform int offsetUbo;
layout(location=0) in vec3 a_Position;
layout(location=1) in vec3 a_Normal;
layout(location=3) in vec3 a_Color; // Native skinBits joint indices and weights.
layout(location=0) out vec3 localPosition;
layout(location=1) out vec3 worldNormal;
layout(location=2) out vec3 viewPosition;
layout(location=3) flat out int materialIndex;

void main()
{
    uvec3 skinBits=floatBitsToUint(a_Color);
    uvec4 joint=uvec4(skinBits.x&255u,(skinBits.x>>8u)&255u,(skinBits.x>>16u)&255u,skinBits.x>>24u);
    vec4 weight=vec4(skinBits.y&65535u,skinBits.y>>16u,skinBits.z&65535u,skinBits.z>>16u);
    weight/=max(dot(weight,vec4(1)),1.0);
    mat4 skin=bones.matrices[skeleton.offset+joint.x]*weight.x+
              bones.matrices[skeleton.offset+joint.y]*weight.y+
              bones.matrices[skeleton.offset+joint.z]*weight.z+
              bones.matrices[skeleton.offset+joint.w]*weight.w;
#ifdef GE_CAMERA_RELATIVE
    mat4 modelSkin=geRelative.model*skin;
    vec4 vp=geRelative.modelView*skin*vec4(a_Position,1);
#else
    mat4 modelSkin=scene.objects[offsetUbo+gl_InstanceID].model*skin;
    vec4 vp=camera.view*modelSkin*vec4(a_Position,1);
#endif
    localPosition=a_Position;
    worldNormal=normalize(transpose(inverse(mat3(modelSkin)))*a_Normal);
    viewPosition=vp.xyz;
    materialIndex=scene.objects[offsetUbo+gl_InstanceID].material;
    gl_Position=camera.proj*vp;
}
