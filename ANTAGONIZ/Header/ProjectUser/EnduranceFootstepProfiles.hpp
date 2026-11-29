#pragma once

#include "Miscellaneous/ProceduralTerrainBiomes.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/vec3.hpp>

namespace EnduranceCharacter
{
// CPU recipe for one grounded foot impact. Color is linear diffuse reflectance,
// not display RGB or emission. Radii are metres; lift/spread are metres/second.
// Density controls quantity only; opacity controls each particle's extinction.
// These are base recipes. The renderer applies the shared quantity/lifetime/size
// multipliers and bounds its fixed pool; grains names the base count (0..4).
struct FootstepProfile
{
    glm::vec3 color{.27f, .23f, .17f};
    float opacity = .14f;
    float lifeSeconds = .65f;
    float initialRadius = .016f;
    float finalRadius = .14f;
    float lift = .16f;
    float spread = .27f;
    unsigned grains = 2;
    float density = .55f;
};

namespace FootstepProfileDetail
{
// Entries deliberately follow the authoritative stable biome IDs, rather than
// temperature/humidity indices. A new biome requires an explicit recipe review.
inline const std::array<FootstepProfile, 26> Profiles{{
    // color                   opacity life   r0     r1    lift spread grains density
    {{.78f, .86f, .91f}, .20f, .68f, .019f, .18f, .21f, .31f, 2, .75f}, //  0 PolarIce: loose pale frost
    {{.63f, .69f, .70f}, .22f, .76f, .020f, .20f, .23f, .34f, 2, .78f}, //  1 FrozenTundra
    {{.43f, .47f, .42f}, .18f, .70f, .018f, .17f, .20f, .30f, 2, .65f}, //  2 Tundra: pale dry soil/frost
    {{.17f, .14f, .085f},.10f, .55f, .012f, .11f, .13f, .23f, 2, .42f}, //  3 Taiga: needle litter
    {{.105f,.09f, .055f},.07f, .30f, .009f, .040f,.07f, .14f, 3, .20f}, //  4 BorealBog: damp specks
    {{.43f, .46f, .43f}, .13f, .48f, .011f, .095f,.17f, .27f, 3, .35f}, //  5 RockyTundra: sparse light grit
    {{.37f, .31f, .20f}, .22f, .83f, .020f, .21f, .23f, .35f, 2, .78f}, //  6 ColdSteppe
    {{.18f, .14f, .080f},.10f, .56f, .012f, .11f, .13f, .23f, 2, .42f}, //  7 BorealForest
    {{.21f, .17f, .100f},.12f, .60f, .013f, .12f, .15f, .25f, 2, .48f}, //  8 ColdForest
    {{.14f, .14f, .095f},.07f, .30f, .010f, .045f,.08f, .15f, 3, .22f}, //  9 ColdMarsh
    {{.43f, .31f, .160f},.25f, .90f, .022f, .23f, .24f, .38f, 3, .86f}, // 10 DryPlain
    {{.26f, .23f, .120f},.13f, .62f, .014f, .13f, .15f, .26f, 2, .52f}, // 11 Meadow
    {{.20f, .14f, .070f},.11f, .57f, .013f, .11f, .14f, .24f, 2, .45f}, // 12 TemperateForest
    {{.115f,.09f, .045f},.08f, .43f, .011f, .080f,.10f, .19f, 2, .34f}, // 13 TemperateRainforest
    {{.12f, .11f, .060f},.065f,.28f, .009f, .040f,.07f, .14f, 3, .20f}, // 14 TemperateMarsh
    {{.46f, .39f, .280f},.14f, .50f, .012f, .10f, .18f, .28f, 3, .36f}, // 15 RockDesert: grit, not a sand plume
    {{.50f, .34f, .150f},.29f,1.02f, .024f, .25f, .26f, .43f, 3, .92f}, // 16 DrySavanna
    {{.37f, .28f, .115f},.21f, .82f, .019f, .20f, .21f, .34f, 2, .74f}, // 17 Savanna
    {{.27f, .18f, .080f},.16f, .70f, .016f, .16f, .18f, .30f, 2, .58f}, // 18 DryJungle
    {{.14f, .105f,.050f},.085f,.46f, .011f, .085f,.11f, .20f, 2, .36f}, // 19 TropicalJungle
    {{.15f, .13f, .120f},.24f, .92f, .021f, .23f, .25f, .39f, 3, .90f}, // 20 VolcanicDesert: dark ash, never glowing
    {{.49f, .17f, .075f},.34f,1.15f, .027f, .29f, .29f, .48f, 3,1.00f}, // 21 RedDesert: abundant fine red sand
    {{.55f, .38f, .180f},.31f,1.06f, .025f, .27f, .26f, .44f, 3, .96f}, // 22 AridPlateau: ochre dust
    {{.18f, .105f,.050f},.13f, .62f, .014f, .13f, .16f, .27f, 2, .50f}, // 23 BurningJungle: ordinary dry/charred litter
    {{.095f,.095f,.045f},.06f, .27f, .009f, .035f,.065f,.13f, 3, .18f}, // 24 TropicalMangrove: tiny damp specks
    {{0.f,  0.f,  0.f },0.f,  0.f,  0.f,   0.f,  0.f,  0.f, 0,0.f }  // 25 Marine: no ground dust
}};
static_assert(Profiles.size() == ProceduralTerrain::BiomeCount,
    "Update footstep recipes when the authoritative biome catalog changes");
}

inline FootstepProfile profileForBiome(std::uint32_t biomeId) noexcept
{
    return biomeId < FootstepProfileDetail::Profiles.size()
        ? FootstepProfileDetail::Profiles[biomeId] : FootstepProfile{};
}

inline FootstepProfile profileForBiome(int biomeId) noexcept
{
    return biomeId >= 0 ? profileForBiome(static_cast<std::uint32_t>(biomeId)) : FootstepProfile{};
}
}
