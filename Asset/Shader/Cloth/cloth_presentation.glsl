#ifndef GE_CLOTH_PRESENTATION_GLSL
#define GE_CLOTH_PRESENTATION_GLSL
#include "../Geometry/camera_relative.glsl"

// CPU XPBD remains the only cloth simulator. This stage presents its completed
// snapshot while body-attached vertices follow the current shared bone pose.
layout(std430, binding = 4) readonly buffer ClothBones { mat4 matrix[]; } clothBones;
layout(std430, binding = 5) readonly buffer ClothBoneOffset { uint first; } clothBoneOffset;
struct ClothVertex { vec4 position; vec4 normal; vec4 tangent; vec4 worldVelocity; };
layout(std430, binding = 6) readonly buffer DeformedCloth
{
    mat4 sourceWorld;
    vec4 presentation;
    ClothVertex vertex[];
} cloth;

layout(location = 0) in vec3 a_Position;
layout(location = 3) in vec3 a_Color;

mat4 geClothCurrentSkin(mat4 currentModel)
{
    uvec3 packedSkin = floatBitsToUint(a_Color);
    uvec4 ids = uvec4(packedSkin.x, packedSkin.x >> 8u, packedSkin.x >> 16u, packedSkin.x >> 24u) & 255u;
    vec4 weights = vec4(packedSkin.y & 65535u, packedSkin.y >> 16u, packedSkin.z & 65535u, packedSkin.z >> 16u);
    weights /= max(dot(weights, vec4(1.0)), 1.0);
    uint first = clothBoneOffset.first;
    return currentModel * (clothBones.matrix[first + ids.x] * weights.x
        + clothBones.matrix[first + ids.y] * weights.y
        + clothBones.matrix[first + ids.z] * weights.z
        + clothBones.matrix[first + ids.w] * weights.w);
}

float geClothPinWeight(ClothVertex deformedVertex)
{
    float pin = clamp(deformedVertex.normal.w, 0.0, 1.0);
    return pin >= 0.9999 ? 1.0 : pin;
}

#ifdef GE_CAMERA_RELATIVE
mat4 geClothRelativeSource(mat4 currentModel)
{
    // Actor-local snapshots contain mesh-space positions. Present them in the
    // same precise frame as the pinned skin, without a world-space round trip.
    if (cloth.presentation.z > 0.5) return currentModel;
    mat4 relativeSource = cloth.sourceWorld;
    relativeSource[3].xyz -= geRelative.worldOrigin.xyz;
    return relativeSource;
}
#endif

vec4 geClothWorldPosition(ClothVertex deformedVertex, mat4 currentModel, out mat4 currentSkin)
{
    float pin = geClothPinWeight(deformedVertex);
    currentSkin = mat4(1.0);
    // Fully pinned geometry never depends on snapshot age or simulated speed.
    if (pin >= 1.0)
    {
        currentSkin = geClothCurrentSkin(currentModel);
        return currentSkin * vec4(a_Position, 1.0);
    }
    vec3 velocity = deformedVertex.worldVelocity.xyz;
#ifdef GE_CAMERA_RELATIVE
    mat4 source = geClothRelativeSource(currentModel);
#else
    mat4 source = cloth.sourceWorld;
#endif
    // Actor-local accessories carry a relative velocity in mesh units. Their
    // latest completed CPU shape follows the current rigid actor frame, even
    // while a worker processes its next pose. Generic world cloth is unchanged.
    if (cloth.presentation.z > 0.5) velocity = mat3(source) * velocity;
    float speed = length(velocity);
    if (any(isnan(velocity)) || any(isinf(velocity)) || isnan(speed) || isinf(speed)) velocity = vec3(0.0);
    else velocity *= min(1.0, clamp(cloth.presentation.y, 0.0, 300.0) / max(speed, 0.00001));
    float age = cloth.presentation.x;
    age = isnan(age) || isinf(age) ? 0.0 : clamp(age, 0.0, 1.0 / 30.0);
    vec4 physical = source * deformedVertex.position + vec4(velocity * age, 0.0);
    if (pin <= 0.0) return physical;
    currentSkin = geClothCurrentSkin(currentModel);
    return mix(physical, currentSkin * vec4(a_Position, 1.0), pin);
}

vec3 geClothUnit(vec3 value, vec3 fallback)
{
    float squared = dot(value, value);
    return squared > 1e-12 && !isnan(squared) && !isinf(squared)
        ? value * inversesqrt(squared) : fallback;
}
#endif
