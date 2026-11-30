// Shared launch cone for the engine particle solver and analytic emitters.
// The including shader supplies rand(inout uint seed), preserving its RNG.
#ifndef GE_PARTICLE_CONE_GLSL
#define GE_PARTICLE_CONE_GLSL
vec3 randomDirectionInCone(inout uint seed, vec3 axis, float angleDeg)
{
    axis = normalize(axis);
    float angleRad = radians(angleDeg);

    float cosMax = cos(angleRad);

    float u = rand(seed);
    float v = rand(seed);

    float cosTheta = mix(1.0, cosMax, u);
    float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
    float phi = 6.28318530718 * v;

    vec3 localDir = vec3(
        cos(phi) * sinTheta,
        sin(phi) * sinTheta,
        cosTheta
    );

    vec3 up = abs(axis.z) < 0.999 ? vec3(0, 0, 1) : vec3(1, 0, 0);
    vec3 tangent = normalize(cross(up, axis));
    vec3 bitangent = cross(axis, tangent);

    return tangent * localDir.x +
        bitangent * localDir.y +
        axis * localDir.z;
}
#endif
