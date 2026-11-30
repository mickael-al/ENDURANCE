#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// Small, game-owned selection of movement recordings. This layer has no
// OpenAL objects and never decodes audio. The player owns residency/playback.
namespace EnduranceCharacterAudio
{
enum class Surface : std::size_t
{
    Dirt, Grass, Gravel, Leaves, Metal, Mud, Rock, Sand, Snow, HardSnow,
    Tile, Water, Wood, Count
};
enum class Cue : std::size_t { Walk, Run, Jump, Land, Scrape, Count };
inline constexpr std::size_t SurfaceCount = static_cast<std::size_t>(Surface::Count);
inline constexpr std::size_t CueCount = static_cast<std::size_t>(Cue::Count);
inline constexpr unsigned FootstepVariantLimit = 6;

struct Clip
{
    std::string path; // Complete playable path; also the stable cache identity.
    float gain = 1.0f;
    std::uint64_t decodedBytes = 0;
    float durationSeconds = 0.0f;
};
using Variants = std::vector<Clip>;
struct SurfaceBank { std::array<Variants, CueCount> cues; };
struct Catalog
{
    std::array<SurfaceBank, SurfaceCount> surfaces;
    Variants jumpVoices, landVoices;
    std::vector<std::string> warnings;
};

// Call once on a loading worker. Reads directory entries and WAV headers only;
// bounds each bank to 6 walk/run and 2 jump/land/scrape variants. Missing banks
// remain empty, allowing the player to use its already-resident dirt fallback.
Catalog loadCatalog(const std::string& effectRoot);
Surface surfaceForBiome(int biome) noexcept;
const char* surfaceName(Surface surface) noexcept;
}
