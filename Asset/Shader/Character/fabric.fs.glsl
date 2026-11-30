#version 450
#include "../Geometry/gbuffer_position.glsl"
#include "../Geometry/gbuffer_geometry.glsl"
#ifdef GE_CAMERA_RELATIVE
#include "../Geometry/relative_material.glsl"
#endif

// Shared by skinned clothes and the simulated rope. The
// ordinary deferred light pass provides PBR, IBL, SSAO and atmospheric lighting.
layout(std430, binding = 0) buffer UniformBufferCamera
{
    vec3 camPos;
    mat4 view;
    mat4 invView;
    mat4 proj;
} ubc;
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
layout(std430, binding = 2) buffer UniformBufferMaterials { StructUBM ubm[]; } materials;
layout(binding = 0) uniform sampler2D albedoTexture;
layout(binding = 1) uniform sampler2D normalTexture;
layout(binding = 2) uniform sampler2D metallicTexture;
layout(binding = 3) uniform sampler2D roughnessTexture;
layout(binding = 4) uniform sampler2D oclusionTexture;
layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in vec3 Color;
layout(location = 2) in vec3 ViewPos;
layout(location = 3) in mat3 TBN;
layout(location = 6) flat in int imaterial;
layout(location = 0) out vec2 gPosition;
layout(location = 1) out vec3 gNormal;
layout(location = 2) out vec4 gColor;
layout(location = 3) out vec3 gOther;

vec3 safeNormalize(vec3 value, vec3 fallback)
{
    if (any(isnan(value)) || any(isinf(value))) return fallback;
    float scale = max(max(abs(value.x), abs(value.y)), abs(value.z));
    if (!(scale > 1e-20)) return fallback;
    value /= scale;
    return value * inversesqrt(dot(value, value));
}

mat3 materialFrame(vec3 smoothNormal)
{
    vec3 axis = abs(smoothNormal.y) < 0.999 ? vec3(0, 1, 0) : vec3(1, 0, 0);
    vec3 fallbackTangent = safeNormalize(cross(axis, smoothNormal), vec3(1, 0, 0));
    vec3 tangent = safeNormalize(TBN[0] - smoothNormal * dot(TBN[0], smoothNormal), fallbackTangent);
    vec3 bitangent = cross(smoothNormal, tangent);
    // Keep the handedness supplied by the cloth/skinning vertex path.
    if (dot(bitangent, TBN[1]) < 0.0) bitangent = -bitangent;
    return mat3(tangent, bitangent, smoothNormal);
}

void main()
{
    vec3 viewDx = dFdx(ViewPos), viewDy = dFdy(ViewPos);
    float geometryTag = geGBufferGeometryTag(viewDx, viewDy);
    vec4 texel = texture(albedoTexture, fragTexCoord);
    if (texel.a < 0.5) discard;
    StructUBM material = materials.ubm[imaterial];
    // TBN is world-space, while the compact G-buffer position is view-space.
    vec3 geometricNormal = safeNormalize(mat3(ubc.invView) * cross(viewDx, viewDy), vec3(0, 1, 0));
    if (!gl_FrontFacing) geometricNormal = -geometricNormal;
    vec3 smoothNormal = safeNormalize(TBN[2], geometricNormal);
    vec3 mapped = texture(normalTexture, fragTexCoord).xyz * 2.0 - 1.0;
    mapped = mix(vec3(0.0, 0.0, 1.0), mapped, clamp(material.normal, 0.0, 1.0));
    mapped = safeNormalize(mapped, vec3(0, 0, 1));
    gNormal = safeNormalize(materialFrame(smoothNormal) * mapped, smoothNormal);
    // Both visible sides of loose woven cloth need outward-facing lighting.
    if (!gl_FrontFacing) gNormal = -gNormal;
    gColor = vec4(clamp(material.albedo.rgb * texel.rgb, 0.0, 1.0), 1.0);
#ifdef GE_CAMERA_RELATIVE
    gColor.a = GE_CAMERA_RELATIVE_MATERIAL;
#endif
    vec2 aoEmission = texture(oclusionTexture, fragTexCoord).rg;
    gOther = vec3(clamp(material.metallic * texture(metallicTexture, fragTexCoord).r, 0.0, 1.0),
        clamp(material.roughness * texture(roughnessTexture, fragTexCoord).r, 0.045, 1.0),
        clamp(material.ao * aoEmission.r, 0.0, 1.0));
    // Preserve the engine's existing positive-tag emissive material mode.
    // Non-emissive cloth retains its primitive normal for deferred shadow bias.
    float emission = max(material.emit * aoEmission.g, 0.0);
    gPosition = geGBufferPackPosition(ViewPos, emission > 0.0 ? emission : geometryTag);
}
