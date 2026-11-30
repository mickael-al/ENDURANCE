#version 450

layout(std430, binding = 0) buffer UniformBufferCamera
{
    vec3 camPos;
    mat4 view;
    mat4 invView;
    mat4 proj;
} ubc;

struct StructUBO { mat4 ubo; int mat_index; };
layout(std430, binding = 1) buffer UniformBufferObject
{
    StructUBO ubo[];
} objectData;

struct StructUBM
{
    vec4 albedo;
    vec2 offset;
    vec2 tilling;
    float metallic;
    float roughness;
    float normal;
    float ao;
    float emit;
};
layout(std430, binding = 2) buffer UniformBufferMaterials
{
    StructUBM ubm[];
} materialData;

#include "Cloth/cloth_presentation.glsl"

uniform int offsetUbo;
layout(location = 1) in vec3 a_Normal;
layout(location = 2) in vec3 a_Tangents;
layout(location = 4) in vec2 a_TexCoords;
layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out vec3 Color;
layout(location = 2) out vec3 ViewPos;
layout(location = 3) out mat3 TBN;
layout(location = 6) flat out int imaterial;
layout(location = 7) out vec3 WorldPos;

void main()
{
    // DrawElementsInstanced uses a per-shape VBO/IBO, without baseVertex.
    // gl_VertexID therefore indexes this shape's original render vertices.
    ClothVertex deformed = cloth.vertex[gl_VertexID];
#ifdef GE_CAMERA_RELATIVE
    mat4 model = geRelative.model;
#else
    mat4 model = objectData.ubo[offsetUbo + gl_InstanceID].ubo;
#endif
    imaterial = objectData.ubo[offsetUbo + gl_InstanceID].mat_index;
    fragTexCoord = materialData.ubm[imaterial].offset
        + a_TexCoords * materialData.ubm[imaterial].tilling;
    mat4 currentSkin;
    vec4 worldPosition = geClothWorldPosition(deformed, model, currentSkin);
    WorldPos = worldPosition.xyz;
#ifdef GE_CAMERA_RELATIVE
    vec4 viewPosition = vec4(mat3(ubc.view) * worldPosition.xyz, worldPosition.w);
#else
    vec4 viewPosition = ubc.view * worldPosition;
#endif
    ViewPos = viewPosition.xyz;
    Color = vec3(1.0);
#ifdef GE_CAMERA_RELATIVE
    mat3 tangentMatrix = mat3(geClothRelativeSource(model));
#else
    mat3 tangentMatrix = mat3(cloth.sourceWorld);
#endif
    vec3 N = geClothUnit(transpose(inverse(tangentMatrix)) * deformed.normal.xyz, vec3(0.0, 1.0, 0.0));
    vec3 T = geClothUnit(tangentMatrix * deformed.tangent.xyz, vec3(1.0, 0.0, 0.0));
    float pin = geClothPinWeight(deformed);
    if (pin > 0.0)
    {
        mat3 skinBasis = mat3(currentSkin);
        vec3 skinN = geClothUnit(transpose(inverse(skinBasis)) * a_Normal, N);
        vec3 skinT = geClothUnit(skinBasis * a_Tangents, T);
        N = geClothUnit(mix(N, skinN, pin), skinN);
        T = geClothUnit(mix(T, skinT, pin), skinT);
    }
    T = geClothUnit(T - dot(T, N) * N,
        geClothUnit(cross(abs(N.y) < 0.9 ? vec3(0, 1, 0) : vec3(1, 0, 0), N), vec3(1, 0, 0)));
    TBN = mat3(T, normalize(cross(N, T)) * deformed.tangent.w, N);
    gl_Position = ubc.proj * viewPosition;
}
