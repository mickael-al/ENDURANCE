#include "EnduranceFootstepProfiles.hpp"
#include "EnduranceFootstepParticles.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
using EnduranceCharacter::FootstepProfile;
using EnduranceCharacter::profileForBiome;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

bool finite(float value)
{
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}

float luminance(const FootstepProfile& profile)
{
    return .2126f * profile.color.r + .7152f * profile.color.g + .0722f * profile.color.b;
}

// A relative coverage/duration measure, not a physical particle mass. It
// catches a wet biome accidentally inheriting a large, long-lived sand cloud.
float cloudCoverage(const FootstepProfile& profile)
{
    return profile.density * profile.opacity * profile.lifeSeconds *
        profile.finalRadius * profile.finalRadius;
}

bool sameRecipe(const FootstepProfile& a, const FootstepProfile& b)
{
    return a.color == b.color && a.opacity == b.opacity && a.lifeSeconds == b.lifeSeconds &&
        a.initialRadius == b.initialRadius && a.finalRadius == b.finalRadius &&
        a.lift == b.lift && a.spread == b.spread && a.grains == b.grains && a.density == b.density;
}

void validRecipesAndBoundedQuantity()
{
    require(ProceduralTerrain::BiomeCount == 26 && ProceduralTerrain::MarineBiome == 25,
        "Review profile coverage after changing the terrain biome catalog");
    // These identities establish that the semantic checks below use the real
    // stable terrain IDs, not positions in a temperature/humidity matrix.
    require(std::strcmp(ProceduralTerrain::BiomeNames[4], "BorealBog") == 0 &&
        std::strcmp(ProceduralTerrain::BiomeNames[15], "RockDesert") == 0 &&
        std::strcmp(ProceduralTerrain::BiomeNames[21], "RedDesert") == 0 &&
        std::strcmp(ProceduralTerrain::BiomeNames[24], "TropicalMangrove") == 0,
        "Stable biome IDs changed without reviewing their footstep recipes");
    unsigned largestBurst = 0;
    for (std::uint32_t id = 0; id < ProceduralTerrain::BiomeCount; ++id)
    {
        const auto p = profileForBiome(id);
        for (float value : {p.color.r, p.color.g, p.color.b, p.opacity, p.lifeSeconds,
            p.initialRadius, p.finalRadius, p.lift, p.spread, p.density})
            require(finite(value) && value >= 0, "A footstep recipe contains invalid data");
        require(p.color.r <= 1 && p.color.g <= 1 && p.color.b <= 1 && p.opacity <= 1 && p.density <= 1,
            "A footstep recipe is not bounded diffuse reflectance/opacity/density");
        require(p.lifeSeconds <= 1.5f && p.initialRadius <= p.finalRadius && p.finalRadius <= .35f &&
            p.lift <= .75f && p.spread <= .75f && p.grains <= 4,
            "A profile exceeds the short-lived, local footstep effect budget");
        if (id != ProceduralTerrain::MarineBiome)
            require(p.density > 0 && p.opacity > 0 && p.initialRadius > 0 && p.lifeSeconds > 0,
                "A land biome unintentionally disables every footstep particle");
        // The recipe remains unchanged; the renderer scales its original
        // rounded counts centrally, including sparse wetlands.
        const unsigned count = EnduranceFootstepParticles::QuantityMultiplier *
            (static_cast<unsigned>(std::lround(8 * p.density)) +
             static_cast<unsigned>(std::lround(p.grains * p.density)));
        largestBurst = (std::max)(largestBurst, count);
    }
    require(largestBurst <= EnduranceFootstepParticles::ParticlesPerBurst &&
        EnduranceFootstepParticles::MaxBursts * largestBurst <= EnduranceFootstepParticles::MaxParticles,
        "A profile asks the renderer for more than its fixed particle capacity");
    const auto marine = profileForBiome(ProceduralTerrain::MarineBiome);
    require(marine.density == 0 && marine.opacity == 0 && marine.grains == 0,
        "Marine terrain must not create a ground-dust burst");
}

void materialsHaveDifferentMotionAndAppearance()
{
    const auto redSand = profileForBiome(21), ochreSand = profileForBiome(22);
    require(redSand.color.r > redSand.color.g * 2 && ochreSand.color.r > ochreSand.color.g &&
        ochreSand.color.g > ochreSand.color.b,
        "Red and ochre desert dust lost their distinct material colors");
    for (int id : {16, 21, 22})
    {
        const auto p = profileForBiome(id);
        require(p.density >= .85f && p.finalRadius >= .24f && p.lifeSeconds >= .95f,
            "A dry sandy biome no longer produces ample fine, lingering dust");
    }
    for (int id : {4, 9, 14, 24})
    {
        const auto wet = profileForBiome(id);
        require(wet.density <= .25f && wet.opacity <= .10f && wet.finalRadius <= .06f &&
            wet.lifeSeconds <= .4f && wet.grains > 0 && wet.lift < redSand.lift,
            "Wetland footfalls must remain small, brief damp specks");
        require(cloudCoverage(wet) < cloudCoverage(redSand) * .02f,
            "A wetland retained a visually substantial desert dust cloud");
    }
    for (int id : {3, 7, 8, 12, 13, 18, 19, 23})
    {
        const auto forest = profileForBiome(id);
        require(forest.density < redSand.density && forest.opacity < redSand.opacity &&
            forest.finalRadius < redSand.finalRadius && forest.lifeSeconds < redSand.lifeSeconds &&
            cloudCoverage(forest) < cloudCoverage(redSand) * .15f,
            "Forest litter is no longer more subtle than a dry-sand footfall");
    }
    for (int id : {5, 15})
    {
        const auto rock = profileForBiome(id);
        require(rock.density <= .4f && rock.grains >= 2 && rock.finalRadius <= .11f &&
            rock.lifeSeconds <= .55f && luminance(rock) > luminance(profileForBiome(12)),
            "Rocky footfalls must remain sparse, light-colored grit");
    }
    for (int id : {0, 1, 2})
    {
        const auto powder = profileForBiome(id);
        require(luminance(powder) > 2 * luminance(profileForBiome(12)) &&
            powder.finalRadius > profileForBiome(5).finalRadius,
            "Ice/tundra powder lost its pale, softer appearance");
    }
    require(profileForBiome(0).color.b > profileForBiome(0).color.r &&
        luminance(profileForBiome(20)) < luminance(profileForBiome(15)),
        "Ice and volcanic ash should not share the same tinted particle material");
}

void unknownBiomesStayNeutral()
{
    const FootstepProfile neutral;
    for (int id : {-1, 26, (std::numeric_limits<int>::min)(), (std::numeric_limits<int>::max)()})
        require(sameRecipe(profileForBiome(id), neutral), "Invalid signed biome ID did not use neutral soil");
    require(sameRecipe(profileForBiome((std::numeric_limits<std::uint32_t>::max)()), neutral),
        "Invalid unsigned biome ID indexed beyond the recipe table");
    require(neutral.density > 0 && neutral.density < profileForBiome(21).density &&
        cloudCoverage(neutral) < cloudCoverage(profileForBiome(21)),
        "The unknown-biome fallback must remain usable and restrained");
}
}

int main()
{
    try
    {
        validRecipesAndBoundedQuantity();
        materialsHaveDifferentMotionAndAppearance();
        unknownBiomesStayNeutral();
        std::cout << "Footstep profiles: 26 biome IDs, sand/powder/litter/grit/wetland distinctions, marine suppression, bounded quantity and neutral fallback passed.\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << "Footstep profiles FAILED: " << error.what() << '\n';
        return 1;
    }
}
