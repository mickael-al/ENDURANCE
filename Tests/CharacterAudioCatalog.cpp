#include "EnduranceCharacterAudioCatalog.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

namespace fs = std::filesystem;
using namespace EnduranceCharacterAudio;

namespace
{
void word(std::ostream& out, unsigned value, unsigned bytes)
{ for (unsigned i = 0; i < bytes; ++i) out.put(static_cast<char>((value >> (i * 8)) & 255)); }
void wav(const fs::path& file, bool truncated = false)
{
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    // PCM24 with an odd-length metadata chunk: .1 seconds at 48 kHz.
    constexpr unsigned samples = 4800, bytes = samples * 3;
    out.write("RIFF", 4); word(out, 36 + bytes + 10, 4); out.write("WAVE", 4);
    out.write("JUNK", 4); word(out, 1, 4); out.put('x'); out.put(0);
    out.write("fmt ", 4); word(out, 16, 4); word(out, 1, 2); word(out, 1, 2);
    word(out, 48000, 4); word(out, 144000, 4); word(out, 3, 2); word(out, 24, 2);
    out.write("data", 4); word(out, bytes, 4);
    if (!truncated) for (unsigned i = 0; i < bytes; ++i) out.put(0);
}
}

int main(int argc, char** argv)
{
    assert(argc >= 2);
    const fs::path fixtures(argv[1]);
    fs::create_directories(fixtures);
    const auto dirt = fixtures / "Footsteps_Essentials_NOX_SOUND" / "Footsteps_DirtyGround";
    wav(dirt / "Footsteps_DirtyGround_Walk" / "Footsteps_DirtyGround_Walk_01.wav");
    wav(dirt / "Footsteps_DirtyGround_Walk" / "Footsteps_DirtyGround_Walk_02.wav", true);
    auto sparse = loadCatalog(fixtures.string());
    const auto& cues = sparse.surfaces[std::size_t(Surface::Dirt)].cues;
    const auto& walk = cues[std::size_t(Cue::Walk)];
    assert(walk.size() == 1); // Truncated takes never enter the resident cache.
    assert(walk[0].decodedBytes == 9600 && walk[0].durationSeconds > .099f && walk[0].durationSeconds < .101f);
    assert(cues[std::size_t(Cue::Jump)].size() == 1 && cues[std::size_t(Cue::Scrape)].size() == 1);
    assert(cues[std::size_t(Cue::Scrape)][0].path == walk[0].path);
    assert(cues[std::size_t(Cue::Scrape)][0].gain < walk[0].gain);
    assert(!sparse.warnings.empty() && sparse.jumpVoices.empty() && sparse.landVoices.empty());
    assert(surfaceForBiome(-1) == Surface::Dirt && surfaceForBiome(100) == Surface::Dirt);
    assert(surfaceForBiome(0) == Surface::HardSnow && surfaceForBiome(21) == Surface::Sand);
    assert(surfaceForBiome(25) == Surface::Sand); // Marine biome alone is no splash trigger.
    for (int biome = 0; biome < 26; ++biome) assert(std::size_t(surfaceForBiome(biome)) < SurfaceCount);

    if (argc > 2 && fs::exists(fs::path(argv[2]) / "Footsteps_Essentials_NOX_SOUND"))
    {
        const auto catalog = loadCatalog(argv[2]);
        const auto second = loadCatalog(argv[2]);
        std::set<std::string> unique;
        std::uint64_t total = 0, largestBank = 0;
        for (std::size_t surface = 0; surface < SurfaceCount; ++surface)
        {
            std::set<std::string> local;
            std::uint64_t bankBytes = 0;
            for (std::size_t cue = 0; cue < CueCount; ++cue)
            {
                const auto& variants = catalog.surfaces[surface].cues[cue];
                assert(!variants.empty() && variants.size() <= (cue <= std::size_t(Cue::Run) ? FootstepVariantLimit : 2u));
                assert(variants.size() == second.surfaces[surface].cues[cue].size());
                for (std::size_t take = 0; take < variants.size(); ++take)
                {
                    const auto& clip = variants[take];
                    assert(clip.path == second.surfaces[surface].cues[cue][take].path);
                    assert(clip.decodedBytes > 0 && clip.durationSeconds > 0 && clip.durationSeconds <= 1.5f);
                    assert(clip.gain > 0 && clip.gain <= 1);
                    assert(clip.path.find("Jump_Big") == std::string::npos);
                    if (unique.insert(clip.path).second) total += clip.decodedBytes;
                    if (local.insert(clip.path).second) bankBytes += clip.decodedBytes;
                }
            }
            largestBank = (std::max)(largestBank, bankBytes);
        }
        assert(catalog.jumpVoices.size() == 3 && catalog.landVoices.size() == 3);
        for (const auto* voices : {&catalog.jumpVoices, &catalog.landVoices})
            for (const auto& clip : *voices)
            {
                assert(clip.path.find("Voice_Female_V2_") != std::string::npos);
                assert(clip.durationSeconds < .4f);
                if (unique.insert(clip.path).second) total += clip.decodedBytes;
            }
        assert(catalog.warnings.empty());
        std::cout << "Selected " << unique.size() << " unique clips, " << total
            << " decoded bytes; largest surface bank " << largestBank << " bytes\n";
    }
    std::cout << "Character audio catalog tests passed\n";
}
