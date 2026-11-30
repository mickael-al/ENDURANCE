#version 450

// Engine default. ENDURANCE selects the precompiled SSAO_ACTIVE=0 variant.
#ifndef SSAO_ACTIVE
#define SSAO_ACTIVE 1
#endif
#include "Geometry/gbuffer_position.glsl"
#include "Atmosphere/lighting.glsl"
#include "Shadow/spot_surface.glsl"
#include "Geometry/gbuffer_geometry.glsl"
#include "Lighting/foliage.glsl"
#ifdef GE_CAMERA_RELATIVE
#include "Geometry/camera_relative.glsl"
#include "Geometry/relative_material.glsl"
#endif

#define SHADOW_MAP_CASCADE_COUNT 4
#define SHADOW_MAP_CUBE_COUNT 6

const float PI = 3.14159265359;

layout(std430, binding = 0) buffer UniformBufferCamera
{
	vec3 camPos;
	mat4 view;
	mat4 invView;
	mat4 proj;
} ubc;

struct StructUBL
{
	vec3 position;
	vec3 color;
	vec3 direction;
	float range;
	float spotAngle;
	int status;
	int shadowID;
	int minPlaneID;//default -1
	int maxPlaneID;//default -1
	float shadowDepthBias; // texels; occupies existing std430 padding
	float shadowNormalBias; // texels; light stride remains 80 bytes
};

layout(std430, binding = 1) buffer UniformBufferLight
{
	StructUBL ubl[];
} ubl;

layout(std430, binding = 2) buffer UniformBufferDivers
{
	int maxLight;
	float u_time;
	float gamma;
	float ambiant;
	float fov;	
	bool ortho;
} ubd;

struct StructShadow
{
	mat4 projview;
	vec3 pos;
	float splitDepth;
};

layout(std430, binding = 3) buffer UniformBufferShadow
{
	StructShadow s[];
} ubs;

#if SSAO_ACTIVE
layout(std430, binding = 4) buffer UniformBufferSSAO
{
	vec4 samples[];
} ubssao;
#endif

struct PlaneLightHidden
{
	vec4 position;
	vec4 axisX;
	vec4 axisY;
	vec4 axisZ;
};

layout(std430, binding = 5) buffer UniformBufferPlH
{
	PlaneLightHidden data[];
} ubplh;

const float PLANE_SIDE_EPSILON = 0.001;

bool isLightHiddenByPlane(int lightIndex, vec3 fragmentWorldPosition)
{
	int minPlaneID = ubl.ubl[lightIndex].minPlaneID;
	int maxPlaneID = ubl.ubl[lightIndex].maxPlaneID;

	for (int planeIndex = minPlaneID; planeIndex < maxPlaneID; ++planeIndex)
	{
		PlaneLightHidden plane = ubplh.data[planeIndex];
		vec3 lightRelative = ubl.ubl[lightIndex].position - plane.position.xyz;
		vec3 fragmentRelative = fragmentWorldPosition - plane.position.xyz;

		float lightSide = dot(lightRelative, plane.axisZ.xyz);
		float fragmentSide = dot(fragmentRelative, plane.axisZ.xyz);

		bool oppositeSides =
			(lightSide > PLANE_SIDE_EPSILON && fragmentSide < -PLANE_SIDE_EPSILON) ||
			(lightSide < -PLANE_SIDE_EPSILON && fragmentSide > PLANE_SIDE_EPSILON);
		if (!oppositeSides)
		{
			continue;
		}

		float intersectionRatio = lightSide / (lightSide - fragmentSide);
		vec3 intersection = mix(lightRelative, fragmentRelative, intersectionRatio);

		float localX = dot(intersection, plane.axisX.xyz);
		float localY = dot(intersection, plane.axisY.xyz);
		if (abs(localX) <= plane.position.w &&
			abs(localY) <= plane.axisZ.w)
		{
			return true;
		}
	}
	return false;
}

float DistributionGGX(vec3 N, vec3 H, float roughness)
{
	float a = roughness * roughness;
	float a2 = a * a;
	float NdotH = max(dot(N, H), 0.0);
	float NdotH2 = NdotH * NdotH;

	float num = a2;
	float denom = (NdotH2 * (a2 - 1.0) + 1.0);
	denom = PI * denom * denom;

	return num / denom;
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
	float r = (roughness + 1.0);
	float k = (r * r) / 8.0;

	float num = NdotV;
	float denom = NdotV * (1.0 - k) + k;

	return num / denom;
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness)
{
	float NdotV = max(dot(N, V), 0.0);
	float NdotL = max(dot(N, L), 0.0);
	float ggx2 = GeometrySchlickGGX(NdotV, roughness);
	float ggx1 = GeometrySchlickGGX(NdotL, roughness);

	return ggx1 * ggx2;
}

vec3 fresnelSchlick(float cosTheta, vec3 F0)
{
	// Normalized dot products can round slightly above one (camera at light).
	return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

vec3 fresnelSchlickRoughness(float cosTheta, vec3 F0, float roughness)
{
	return F0 + (max(vec3(1.0 - roughness), F0) - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

const mat4 biasMat = mat4(
	0.5, 0.0, 0.0, 0.0,
	0.0, 0.5, 0.0, 0.0,
	0.0, 0.0, 0.5, 0.0,
	0.5, 0.5, 0.5, 1.0
);

layout(binding = 0) uniform sampler2D gPosition;
layout(binding = 1) uniform sampler2D gNormal;
layout(binding = 2) uniform sampler2D gColor;
layout(binding = 3) uniform sampler2D gOther;
layout(binding = 4) uniform sampler2DArray shadowDepth;
#if SSAO_ACTIVE
layout(binding = 5) uniform sampler2D texNoise;
#endif
layout(binding = 6) uniform samplerCube irradianceMap;
layout(binding = 7) uniform samplerCube prefilterMap;
layout(binding = 8) uniform sampler2D brdfLUT;

float calculateBias(vec4 shadowCoord, vec3 normal, vec3 lightDir)
{
	// Finite slope bias, including grazing incidence and slight dot overshoot.
	float cosine = clamp(dot(normal, lightDir), 0.0, 1.0);
	float slope = sqrt(max(1.0 - cosine * cosine, 0.0)) / max(cosine, 0.1);
	return min(0.005 * slope, 0.01);
}

float textureProj(vec4 shadowCoord, vec2 offset, uint cascadeIndex, float bias)
{
	vec2 uv = shadowCoord.xy + offset;
	// biasMat has already mapped clip coordinates to [0,1]. Outside taps
	// are lit; clamping them to the edge would repeat unrelated occluders.
	if (shadowCoord.z < 0.0 || shadowCoord.z > 1.0 ||
		any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))))
		return 1.0;
	float depth = texture(shadowDepth, vec3(uv, cascadeIndex)).r;
	return depth < shadowCoord.z - bias ? 0.0 : 1.0;
}

float filterPCF(vec4 sc, uint cascadeIndex, float bias)
{
	// Keep homogeneous W until this check: dividing at the call site loses
	// the sign needed to reject receivers behind perspective shadow cameras.
	if (!(sc.w > 0.0)) return 1.0;
	sc /= sc.w;
	if (any(lessThan(sc.xyz, vec3(0.0))) || any(greaterThan(sc.xyz, vec3(1.0))))
		return 1.0;
	vec2 texel = 1.0 / vec2(textureSize(shadowDepth, 0).xy);
	float shadowFactor = 0.0;
	for (int x = -1; x <= 1; ++x)
		for (int y = -1; y <= 1; ++y)
			shadowFactor += textureProj(sc, vec2(x, y) * texel, cascadeIndex, bias);
	return shadowFactor / 9.0;
}

in vec2 v_UV;

#if SSAO_ACTIVE
#include "SSAO/evaluate.glsl"
#endif

out vec3 o_FragColor;

// With the define disabled these inline helpers reduce to the original SSBO
// reads. In the opt-in variant only tagged character pixels use local data.
mat4 geLightingShadowMatrix(uint layer, bool relativeSurface)
{
#ifdef GE_CAMERA_RELATIVE
    if (relativeSurface) return geRelativeShadowMatrix(int(layer));
#endif
    return ubs.s[layer].projview;
}
vec3 geLightingLightPosition(int lightIndex, bool relativeSurface)
{
#ifdef GE_CAMERA_RELATIVE
    if (relativeSurface) return geRelativeLightPosition(lightIndex);
#endif
    return ubl.ubl[lightIndex].position;
}

void main()
{	
	vec4 viewPos = geGBufferReadPosition(gPosition, ivec2(gl_FragCoord.xy), ubc.proj);
	vec3 normal = texture(gNormal, v_UV).rgb;
	vec4 col = texture(gColor, v_UV).rgba;
	vec3 other = texture(gOther, v_UV).rgb;//metallic roughness ao emit

	// Evaluate geometry derivatives before sky/material/light/cascade branches.
	// Differentiate in view space before adding a potentially large world origin.
	vec3 worldPos = (ubc.invView * vec4(viewPos.xyz, 1)).xyz;
    vec3 absoluteWorldPos = worldPos;
    bool relativeSurface = false;
#ifdef GE_CAMERA_RELATIVE
    relativeSurface = geCameraRelativeMaterial(col.a);
    if (relativeSurface)
    {
        // Small view-space reconstruction; the shared origin never enters
        // reflection, attenuation or shadow receiver arithmetic.
        worldPos = mat3(ubc.invView) * viewPos.xyz;
        absoluteWorldPos = geRelativeAbsolutePosition(worldPos);
    }
#endif
	vec3 shadowWorldDx = mat3(ubc.invView) * dFdx(viewPos.xyz);
	vec3 shadowWorldDy = mat3(ubc.invView) * dFdy(viewPos.xyz);
	vec3 shadowGeometricNormal, viewGeometricNormal;
	if (geGBufferGeometricNormal(viewPos.a, viewGeometricNormal))
		shadowGeometricNormal = mat3(ubc.invView) * viewGeometricNormal;
	else
		shadowGeometricNormal = geDirectionalSurfaceNormal(shadowWorldDx, shadowWorldDy);
	// Bound float storage/reconstruction error at the receiver distance.
	vec3 shadowPositionError = 4.0 * 1.1920928955078125e-7 * max(
		abs(ubc.invView[0].xyz) * abs(viewPos.x) + abs(ubc.invView[1].xyz) * abs(viewPos.y)
		+ abs(ubc.invView[2].xyz) * abs(viewPos.z), abs(worldPos));

	// The engine fullscreen triangle carries legacy repeat UVs (Y in [-1,0]).
	// Atmospheric volumes require normalized screen coordinates at this pixel.
	vec2 atmosphereUV = gl_FragCoord.xy * uAtmosphereInvResolution;

	if (viewPos.a == -2.0)
	{
		o_FragColor = geAtmCompositeSky(col.rgb, atmosphereUV);
		return;
	}
	vec3 color = col.rgb;
	color = pow(color, vec3(ubd.gamma));

	vec3 V = normalize(ubc.camPos - worldPos);
#ifdef GE_CAMERA_RELATIVE
    if (relativeSurface) V = normalize(-worldPos);
#endif
	float foliage = geFoliageAmount(col.a);
	// Authored clump normals keep a stable diffuse response on both card sides.
	// Orient only the specular frame toward the viewer for a thin two-sided leaf.
	vec3 specularNormal = normal;
	if (foliage > 0.0 && dot(normal, V) < 0.0) specularNormal = -normal;

	vec3 F0 = vec3(0.04);
	F0 = mix(F0, color, other.x);
	if (viewPos.a <= 0)
	{
		// Reflectance equation
		vec3 Lo = vec3(0.0);
		for (int i = 0; i < ubd.maxLight; i++)
		{
			if (!geAtmosphereLightEnabled(i)) continue;
			if (isLightHiddenByPlane(i, absoluteWorldPos))
			{
				continue;
			}
			vec3 L = normalize(geLightingLightPosition(i, relativeSurface) - worldPos);
			float distance = length(geLightingLightPosition(i, relativeSurface) - worldPos);
			float shadow = 1.0;
			float attenuation = 1.0 / (distance * distance);
			vec3 radiance = ubl.ubl[i].color * attenuation * ubl.ubl[i].range;
			if (ubl.ubl[i].status == 0)
			{
				L = normalize(-ubl.ubl[i].direction);
			}
			vec3 halfVector = V + L;
			vec3 H = halfVector * inversesqrt(max(dot(halfVector, halfVector), 1e-8));

			// Cook-Torrance BRDF
			vec3 F = fresnelSchlick(max(dot(H, V), 0.001), F0);

			vec3 kS = F;
			vec3 kD = vec3(1.0) - kS;
			kD *= 1.0 - other.x;

			vec3 specular = vec3(0.0);
			// Uniform per light: the lunar area reflection already comes from IBL.
			if (geAtmosphereDirectSpecular(i) > 0.0)
			{
				float NDF = DistributionGGX(specularNormal, H, other.y);
				float G = GeometrySmith(specularNormal, V, L, other.y);
				vec3 numerator = NDF * G * F;
				float denominator = 4.0 * max(dot(specularNormal, V), 0.0) * max(dot(specularNormal, L), 0.0) + 0.0001;
				specular = (numerator / denominator);
			}

			// Add to outgoing radiance Lo
			float NdotL = max(dot(normal.rgb, L), 0.0);
			vec3 lightResponse = (kD * color / PI + specular) * NdotL;
			if (foliage > 0.0)
			{
				vec2 leafDiffuse = geFoliageDiffuse(normal, V, L, foliage);
				float leafSpecular = mix(NdotL, max(dot(specularNormal, L), 0.0), foliage) * (1.0 - 0.5 * foliage);
				// The reflection half-vector degenerates in exact backlight;
				// it must not suppress the separate thin-leaf transmission.
				lightResponse = color / PI * (kD * leafDiffuse.x + (1.0 - F0) * leafDiffuse.y)
					+ specular * leafSpecular;
			}

			if (ubl.ubl[i].status == 0) // DirLight
			{
				if (ubl.ubl[i].shadowID >= 0)
				{
					uint cascadeIndex = 0;
					for (uint k = 0; k < SHADOW_MAP_CASCADE_COUNT - 1; ++k)
					{
						if (viewPos.z < ubs.s[ubl.ubl[i].shadowID + k].splitDepth)
						{
							cascadeIndex = k + 1;
						}
					}
					vec4 shadowCoord = (biasMat * geLightingShadowMatrix(uint(ubl.ubl[i].shadowID + cascadeIndex), relativeSurface)) * vec4(worldPos, 1.0);
					shadow = geDirectionalSurfaceShadowFromNormal(shadowDepth, shadowCoord,
						int(ubl.ubl[i].shadowID + cascadeIndex), geLightingShadowMatrix(uint(ubl.ubl[i].shadowID + cascadeIndex), relativeSurface),
						shadowGeometricNormal, shadowPositionError,
						vec2(ubl.ubl[i].shadowDepthBias, ubl.ubl[i].shadowNormalBias));
					if (cascadeIndex + 1 < SHADOW_MAP_CASCADE_COUNT)
					{
						uint layer = ubl.ubl[i].shadowID + cascadeIndex;
						float previousSplit = cascadeIndex > 0 ? ubs.s[layer - 1].splitDepth : 0.0;
						float blend = geShadowCascadeBlend(viewPos.z, previousSplit, ubs.s[layer].splitDepth);
						if (blend > 0.0)
						{
							vec4 nextCoord = (biasMat * geLightingShadowMatrix(uint(layer + 1), relativeSurface)) * vec4(worldPos, 1.0);
							float nextShadow = geDirectionalSurfaceShadowFromNormal(shadowDepth, nextCoord,
								int(layer + 1), geLightingShadowMatrix(uint(layer + 1), relativeSurface), shadowGeometricNormal, shadowPositionError,
								vec2(ubl.ubl[i].shadowDepthBias, ubl.ubl[i].shadowNormalBias));
							shadow = mix(shadow, nextShadow, blend);
						}
					}
				}
				Lo += (lightResponse * geAtmosphereDirect(ubl.ubl[i].color * (ubl.ubl[i].range / 10.0), i, absoluteWorldPos, L)) * geAtmosphereShadow(i, shadow, ubd.ambiant);
			}
			else if (ubl.ubl[i].status == 1) // PointLight
			{
				if (ubl.ubl[i].shadowID >= 0)
				{
					for (uint k = 0; k < SHADOW_MAP_CUBE_COUNT && shadow > 0.5f; ++k)
					{
						vec4 shadowCoord = (biasMat * geLightingShadowMatrix(uint(ubl.ubl[i].shadowID + k), relativeSurface)) * vec4(worldPos, 1.0);
						float bias = calculateBias(shadowCoord, normal.rgb, L);
						shadow *= filterPCF(shadowCoord, ubl.ubl[i].shadowID + k, bias);
					}
				}
				Lo += lightResponse * radiance * mix(ubd.ambiant,1.0, shadow);
			}
			else if (ubl.ubl[i].status == 2) // SpotLight
			{
				vec3 lightDir = normalize(ubl.ubl[i].direction);
				float spotAngle = radians(ubl.ubl[i].spotAngle);
				float spotEffect = dot(lightDir, -L);

				if (spotEffect > cos(spotAngle / 2.0))
				{
					if (ubl.ubl[i].shadowID >= 0)
					{
						shadow = geSpotSurfaceShadow(shadowDepth, geLightingShadowMatrix(uint(ubl.ubl[i].shadowID), relativeSurface),
							ubl.ubl[i].shadowID, worldPos, geLightingLightPosition(i, relativeSurface),
							shadowGeometricNormal, shadowPositionError,
							vec2(ubl.ubl[i].shadowDepthBias, ubl.ubl[i].shadowNormalBias));
					}
					float transitionAngle = min(radians(4.0), spotAngle * 0.5);
					float edge0 = cos(spotAngle / 2.0 - transitionAngle);
					float edge1 = cos(spotAngle / 2.0);
					float smoothFactor = smoothstep(edge1, edge0, spotEffect);

					Lo += lightResponse * radiance * pow(smoothFactor, 2.0) * mix(ubd.ambiant, 1.0, shadow);
				}
			}
		}
		//IBL PBR
		float materialNdotV = mix(max(dot(normal, V), 0.0), max(dot(specularNormal, V), 0.0), foliage);
		vec3 R = reflect(-V, normal.rgb);
		vec3 F = fresnelSchlickRoughness(materialNdotV, F0, other.y);

		vec3 kS = F;
		vec3 kD = 1.0 - kS;
		kD *= 1.0 - other.x;

		vec3 irradiance = geAtmosphereIbl(texture(irradianceMap, normal.rgb).rgb);
		if (foliage > 0.0)
		{
			// One extra low-frequency cubemap lookup on foliage pixels only.
			// A constant environment stays constant; no unlit brightness floor.
			vec3 backIrradiance = geAtmosphereIbl(texture(irradianceMap, -normal).rgb);
			irradiance = (irradiance + foliage * backIrradiance) / (1.0 + foliage);
		}
		vec3 diffuse = vec3(ubd.ambiant) * irradiance * color;

		// sample both the pre-filter map and the BRDF lut and combine them together as per the Split-Sum approximation to get the IBL specular part.
		const float MAX_REFLECTION_LOD = 4.0;
		vec3 prefilteredColor = geAtmosphereIbl(textureLod(prefilterMap, R, other.y * MAX_REFLECTION_LOD).rgb);
		vec2 brdf = texture(brdfLUT, vec2(materialNdotV, other.y)).rg;
		vec3 specular = prefilteredColor * (F * brdf.x + brdf.y);
		//IBL PBR

		vec3 ambient = (kD * diffuse + specular) * other.z;
		Lo = max(vec3(0), Lo);
#if SSAO_ACTIVE
		// AO attenuates indirect light; direct light already uses shadow maps.
		// Preserve the material normal (including smoothing/normal maps), in
		// the VIEW space used by the sample hemisphere. Primitive normals
		// remain reserved for shadow bias, to avoid faceting the SSAO.
		vec3 aoNormal = mat3(ubc.view) * normal;
		color = ambient * geSsaoEvaluate(viewPos.xyz, aoNormal, ivec2(gl_FragCoord.xy)) + Lo;
#else
		color = ambient + Lo;
#endif
	}
	else
	{
		color = viewPos.a * color;
	}

	o_FragColor = geAtmComposite(color, absoluteWorldPos, atmosphereUV);
}
