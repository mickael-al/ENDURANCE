#ifndef GE_CAMERA_RELATIVE_GLSL
#define GE_CAMERA_RELATIVE_GLSL

// Optional character frame. CPU double subtraction happens before these float
// matrices are uploaded. Legacy materials neither bind nor read this buffer.
#ifdef GE_CAMERA_RELATIVE
#ifndef GE_RELATIVE_BINDING
#define GE_RELATIVE_BINDING 7
#endif
layout(std430, binding = GE_RELATIVE_BINDING) readonly buffer CameraRelativeFrame
{
    mat4 model;
    mat4 modelView;
    vec4 worldOrigin;
    uvec4 counts; // shadow layers, lights, reserved, reserved
    vec4 data[];  // four columns per shadow matrix, then one position per light
} geRelative;

mat4 geRelativeShadowMatrix(int layer)
{
    uint first = 4u * uint(layer);
    return mat4(geRelative.data[first], geRelative.data[first + 1u],
                geRelative.data[first + 2u], geRelative.data[first + 3u]);
}

vec3 geRelativeLightPosition(int lightIndex)
{
    return geRelative.data[4u * geRelative.counts.x + uint(lightIndex)].xyz;
}

// Use only for broad world effects such as atmosphere, never for geometry,
// local light deltas, derivatives or shadow coordinates.
vec3 geRelativeAbsolutePosition(vec3 relativePosition)
{
    return relativePosition + geRelative.worldOrigin.xyz;
}
#endif
#endif
