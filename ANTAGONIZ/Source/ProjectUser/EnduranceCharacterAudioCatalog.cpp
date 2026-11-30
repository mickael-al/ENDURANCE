#include "EnduranceCharacterAudioCatalog.hpp"
#include "Miscellaneous/ProceduralTerrainBiomes.hpp"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace EnduranceCharacterAudio
{
namespace
{
namespace fs = std::filesystem;
constexpr std::array<const char*, SurfaceCount> Names{{
    "Dirt", "Grass", "Gravel", "Leaves", "Metal", "Mud", "Rock", "Sand",
    "Snow", "Hard snow", "Tile", "Water", "Wood"}};
constexpr std::array<Surface, 26> BiomeSurfaces{{
    Surface::HardSnow, // PolarIce
    Surface::Snow,     // FrozenTundra
    Surface::Dirt,     // Tundra
    Surface::Leaves,   // Taiga
    Surface::Mud,      // BorealBog
    Surface::Gravel,   // RockyTundra
    Surface::Dirt,     // ColdSteppe
    Surface::Leaves,   // BorealForest
    Surface::Leaves,   // ColdForest
    Surface::Mud,      // ColdMarsh
    Surface::Dirt,     // DryPlain
    Surface::Grass,    // Meadow
    Surface::Leaves,   // TemperateForest
    Surface::Mud,      // TemperateRainforest
    Surface::Mud,      // TemperateMarsh
    Surface::Rock,     // RockDesert
    Surface::Dirt,     // DrySavanna
    Surface::Grass,    // Savanna
    Surface::Leaves,   // DryJungle
    Surface::Leaves,   // TropicalJungle
    Surface::Gravel,   // VolcanicDesert
    Surface::Sand,     // RedDesert
    Surface::Gravel,   // AridPlateau
    Surface::Leaves,   // BurningJungle
    Surface::Mud,      // TropicalMangrove
    Surface::Sand      // Marine: a coastal biome is not proof of standing water.
}};
static_assert(BiomeSurfaces.size() == ProceduralTerrain::BiomeCount,
    "Review movement sounds when the authoritative biome list changes");

std::uint32_t le32(const unsigned char* p)
{ return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24; }
std::uint16_t le16(const unsigned char* p)
{ return std::uint16_t(p[0]) | std::uint16_t(p[1]) << 8; }

// No sample read, allocation proportional to file length, or OpenAL work.
bool header(const fs::path& path, Clip& result)
{
    std::error_code ec;
    const auto fileBytes = fs::file_size(path, ec);
    if (ec || fileBytes < 44) return false;
    std::ifstream in(path, std::ios::binary);
    unsigned char riff[12]{};
    if (!in.read(reinterpret_cast<char*>(riff), sizeof(riff)) ||
        std::memcmp(riff, "RIFF", 4) || std::memcmp(riff + 8, "WAVE", 4)) return false;
    const std::uint64_t end = std::uint64_t(le32(riff + 4)) + 8;
    if (end > fileBytes || end < 44) return false;
    unsigned channels = 0, bits = 0, rate = 0, align = 0;
    std::uint64_t dataBytes = 0;
    for (std::uint64_t pos = 12; pos + 8 <= end;)
    {
        unsigned char chunk[8]{};
        in.seekg(static_cast<std::streamoff>(pos));
        if (!in.read(reinterpret_cast<char*>(chunk), 8)) return false;
        const auto size = le32(chunk + 4);
        if (std::uint64_t(size) > end - pos - 8) return false;
        if (std::memcmp(chunk, "fmt ", 4) == 0)
        {
            unsigned char fmt[16]{};
            if (size < 16 || !in.read(reinterpret_cast<char*>(fmt), 16) || le16(fmt) != 1) return false;
            channels = le16(fmt + 2); rate = le32(fmt + 4);
            align = le16(fmt + 12); bits = le16(fmt + 14);
        }
        else if (std::memcmp(chunk, "data", 4) == 0) dataBytes = size;
        pos += 8 + size + (size & 1u);
    }
    if ((channels != 1 && channels != 2) || (bits != 8 && bits != 16 && bits != 24) ||
        rate == 0 || align != channels * (bits / 8) || dataBytes == 0 || dataBytes % align) return false;
    const auto frames = dataBytes / align;
    result.path = path.generic_string();
    result.durationSeconds = static_cast<float>(double(frames) / rate);
    // The existing loader converts PCM24 to PCM16; PCM8 remains PCM8.
    result.decodedBytes = frames * channels * (bits == 8 ? 1u : 2u);
    return result.durationSeconds <= 5.0f;
}

bool contains(const std::string& text, const char* token) { return text.find(token) != std::string::npos; }

std::vector<fs::path> waveFiles(const fs::path& root, Catalog& catalog)
{
    std::vector<fs::path> result;
    std::error_code ec;
    fs::recursive_directory_iterator cursor(root, fs::directory_options::skip_permission_denied, ec), end;
    if (ec)
    {
        catalog.warnings.push_back("Movement sound folder unavailable: " + root.generic_string());
        return result;
    }
    for (; cursor != end; cursor.increment(ec))
    {
        if (ec) { ec.clear(); continue; }
        const auto& file = *cursor;
        if (!file.is_regular_file(ec)) continue;
        const auto extension = file.path().extension().string();
        if (extension == ".wav" || extension == ".WAV") result.push_back(file.path());
    }
    std::sort(result.begin(), result.end());
    return result;
}

// Deterministic spread through the available takes, rather than always using
// the first four consecutive recordings. WAV metadata is read for chosen takes.
Variants select(const std::vector<fs::path>& candidates, unsigned limit, Catalog& catalog, float gain = 1.0f)
{
    Variants result;
    const auto count = (std::min)(candidates.size(), std::size_t(limit));
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto pick = i * candidates.size() / count;
        Clip clip;
        if (header(candidates[pick], clip))
        {
            clip.gain = gain;
            result.push_back(std::move(clip));
        }
        else catalog.warnings.push_back("Unsupported movement WAV: " + candidates[pick].generic_string());
    }
    return result;
}

void fallback(Variants& target, const Variants& source, float gain, unsigned limit = 2)
{
    if (!target.empty()) return;
    for (std::size_t i = 0; i < (std::min)(source.size(), std::size_t(limit)); ++i)
    {
        target.push_back(source[i]);
        target.back().gain *= gain;
    }
}
}

Surface surfaceForBiome(int biome) noexcept
{ return biome >= 0 && biome < int(BiomeSurfaces.size()) ? BiomeSurfaces[biome] : Surface::Dirt; }
const char* surfaceName(Surface surface) noexcept
{ return static_cast<std::size_t>(surface) < Names.size() ? Names[static_cast<std::size_t>(surface)] : "Dirt"; }

Catalog loadCatalog(const std::string& effectRoot)
{
    Catalog result;
    const fs::path root(effectRoot);
    const fs::path footsteps = root / "Footsteps_Essentials_NOX_SOUND";
    constexpr std::array<const char*, SurfaceCount> Folders{{
        "DirtyGround", "Grass", "Gravel", "Leaves", "Metal", "Mud", "Rock", "Sand",
        "Snow", "Snow", "Tile", "Water", "Wood"}};
    // Conservative attenuation only: the harder recordings are louder than
    // grass/dirt. Preserve their transient dynamics without boosting quiet takes.
    constexpr std::array<float, SurfaceCount> Gains{{
        1.0f, 1.0f, .60f, 1.0f, .70f, .85f, .80f, 1.0f, 1.0f, .90f, .60f, .60f, .70f}};
    for (std::size_t surface = 0; surface < SurfaceCount; ++surface)
    {
        const auto files = waveFiles(footsteps / (std::string("Footsteps_") + Folders[surface]), result);
        std::array<std::vector<fs::path>, CueCount> candidates;
        for (const auto& file : files)
        {
            const auto name = file.filename().string();
            const bool hard = contains(name, "_Hard_");
            if (surface == std::size_t(Surface::HardSnow) && !hard) continue;
            if (surface == std::size_t(Surface::Snow) && hard) continue;
            // Choose one texture for metallic/water contact rather than mixing
            // two clearly different recording setups in the same stride.
            if (contains(name, "MetalV2") || contains(name, "WaterV2")) continue;
            Cue cue = Cue::Count;
            if (contains(name, "_Walk_") || contains(name, "Footsteps_Walk_")) cue = Cue::Walk;
            else if (contains(name, "_Run_")) cue = Cue::Run;
            else if (contains(name, "_Jump_Start_")) cue = Cue::Jump;
            else if (contains(name, "_Jump_Land_") || contains(name, "_Jump_Light_")) cue = Cue::Land;
            else if (contains(name, "_Tall_Movement_")) cue = Cue::Scrape;
            if (cue != Cue::Count) candidates[std::size_t(cue)].push_back(file);
        }
        auto& cues = result.surfaces[surface].cues;
        for (std::size_t cue = 0; cue < CueCount; ++cue)
            cues[cue] = select(candidates[cue], cue <= std::size_t(Cue::Run) ? FootstepVariantLimit : 2u,
                result, Gains[surface] * (cue == std::size_t(Cue::Scrape) ? .45f : 1.0f));
        fallback(cues[std::size_t(Cue::Run)], cues[std::size_t(Cue::Walk)], .9f, FootstepVariantLimit);
        fallback(cues[std::size_t(Cue::Jump)], cues[std::size_t(Cue::Walk)], .65f);
        fallback(cues[std::size_t(Cue::Land)], cues[std::size_t(Cue::Run)], .9f);
        // A quiet texture substitute, not an invented long sliding recording.
        // The player limits cadence and pitch; this reuses resident PCM.
        fallback(cues[std::size_t(Cue::Scrape)], cues[std::size_t(Cue::Walk)], .4f);
    }

    // One consistent female performer (V2), short breaths/efforts only. These
    // measured takes last .21-.39 s; attacks, pain, cold and dialogue are absent.
    const auto voices = root / "Voices_Essentials_NOX_SOUND" / "Voice_Female_Jump_Land";
    struct VoiceTake { const char* file; float gain; };
    // Offline RMS comparison of the selected recordings: attenuate louder
    // efforts to the quiet take, without boosting room tone or doing live DSP.
    for (const auto& take : {VoiceTake{"Voice_Female_V2_Jump_Mono_02.wav", .70f},
        VoiceTake{"Voice_Female_V2_Jump_Mono_04.wav", 1.0f},
        VoiceTake{"Voice_Female_V2_Jump_Mono_08.wav", .72f}})
    {
        Clip clip;
        if (header(voices / take.file, clip))
        {
            clip.gain = take.gain;
            result.jumpVoices.push_back(std::move(clip));
        }
    }
    for (const auto& take : {VoiceTake{"Voice_Female_V2_Land_Mono_03.wav", 1.0f},
        VoiceTake{"Voice_Female_V2_Land_Mono_04.wav", .84f},
        VoiceTake{"Voice_Female_V2_Land_Mono_05.wav", .80f}})
    {
        Clip clip;
        if (header(voices / take.file, clip))
        {
            clip.gain = take.gain;
            result.landVoices.push_back(std::move(clip));
        }
    }
    if (result.jumpVoices.empty() || result.landVoices.empty())
        result.warnings.push_back("Selected female jump/landing voices are unavailable");
    return result;
}
}
