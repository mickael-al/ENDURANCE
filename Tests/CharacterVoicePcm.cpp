#include "SoundPcm.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

namespace
{
void process(std::vector<std::int16_t>& pcm, unsigned rate = 48000,
    unsigned channels = 1, float mix = .14f)
{
    Ge::processSoundShortResonance(reinterpret_cast<std::int8_t*>(pcm.data()),
        pcm.size() * sizeof(std::int16_t), rate, channels, 16, mix);
}
double energy(const std::vector<std::int16_t>& pcm, std::size_t first, std::size_t last)
{
    double sum = 0;
    for (std::size_t i = first; i < last; ++i) sum += double(pcm[i]) * pcm[i];
    return sum;
}
}

int main()
{
    std::vector<std::int16_t> original(4800);
    for (std::size_t i = 0; i < original.size(); ++i)
        original[i] = static_cast<std::int16_t>(24000 * std::sin(i * .31));
    for (float mix : {0.0f, -1.0f, (std::numeric_limits<float>::quiet_NaN)(),
        (std::numeric_limits<float>::infinity)()})
    {
        auto pcm = original;
        process(pcm, 48000, 1, mix);
        assert(pcm == original);
    }
    for (unsigned rate : {0u, 7999u, 384001u})
    {
        auto pcm = original;
        process(pcm, rate);
        assert(pcm == original);
    }
    for (unsigned channels : {0u, 3u})
    {
        auto pcm = original;
        process(pcm, 48000, channels);
        assert(pcm == original);
    }
    {
        auto pcm = original;
        Ge::processSoundShortResonance(reinterpret_cast<std::int8_t*>(pcm.data()),
            pcm.size() * 2 - 1, 48000, 1, 16, .14f);
        Ge::processSoundShortResonance(reinterpret_cast<std::int8_t*>(pcm.data()),
            pcm.size() * 2, 48000, 1, 24, .14f);
        assert(pcm == original);
        Ge::processSoundShortResonance(nullptr, 100, 48000, 1, 16, .14f);
    }

    for (unsigned rate : {8000u, 22050u, 44100u, 48000u, 96000u, 384000u})
    {
        std::vector<std::int16_t> silence(rate / 5);
        process(silence, rate);
        assert(std::all_of(silence.begin(), silence.end(), [](auto s) { return s == 0; }));
        std::vector<std::int16_t> impulse(rate / 5);
        impulse[10] = 30000;
        process(impulse, rate);
        assert(impulse[10] >= 25000 && impulse[10] <= 27000); // Direct transient preserved.
        assert(energy(impulse, 11, rate / 20) > 0); // Actual resonance, not just gain reduction.
        assert(energy(impulse, rate / 10, impulse.size()) == 0); // No long echo or ringing.
        for (auto value : impulse) assert(std::abs(int(value)) <= 30000);
        std::vector<std::int16_t> dc(rate / 5, 10000);
        process(dc, rate);
        for (std::size_t i = rate / 10; i < dc.size(); ++i)
            assert(std::abs(int(dc[i]) - 8600) <= 2); // Resonances add no steady DC.
    }

    // Independent stereo histories: one-channel impulse must not leak across
    // channels, and processing an identical mono channel gives identical PCM.
    std::vector<std::int16_t> mono(4800), stereo(9600);
    mono[10] = stereo[20] = 30000;
    process(mono);
    process(stereo, 48000, 2);
    for (std::size_t frame = 0; frame < mono.size(); ++frame)
    {
        assert(stereo[frame * 2] == mono[frame]);
        assert(stereo[frame * 2 + 1] == 0);
    }
    std::vector<std::uint8_t> unsignedSilence(9600, 128);
    Ge::processSoundShortResonance(reinterpret_cast<std::int8_t*>(unsignedSilence.data()),
        unsignedSilence.size(), 48000, 2, 8, .14f);
    assert(std::all_of(unsignedSilence.begin(), unsignedSilence.end(), [](auto s) { return s == 128; }));
    unsignedSilence[20] = 255;
    Ge::processSoundShortResonance(reinterpret_cast<std::int8_t*>(unsignedSilence.data()),
        unsignedSilence.size(), 48000, 2, 8, .14f);
    assert(unsignedSilence[20] > 230 && unsignedSilence[20] < 255);
    for (std::size_t i = 1; i < unsignedSilence.size(); i += 2) assert(unsignedSilence[i] == 128);

    // The coloration must be selective rather than a blanket high-pass. Check
    // a resonant mode against a low-frequency input, after initial transient.
    double modeEnergy = 0, bassEnergy = 0;
    for (int frequency : {1150, 150})
    {
        std::vector<std::int16_t> tone(48000);
        for (std::size_t i = 0; i < tone.size(); ++i)
            tone[i] = static_cast<std::int16_t>(30000 * std::sin(6.283185307179586 * frequency * i / 48000));
        process(tone, 48000, 1, 1.0f);
        const double power = energy(tone, 4800, 43000);
        if (frequency == 1150) modeEnergy = power; else bassEnergy = power;
    }
    assert(modeEnergy > bassEnergy * 100);

    auto bounded = original;
    auto clamped = original;
    process(bounded, 48000, 1, 1.0f);
    process(clamped, 48000, 1, 1000.0f);
    assert(bounded == clamped);

    std::vector<std::int16_t> oneSecond(48000);
    for (std::size_t i = 0; i < oneSecond.size(); ++i) oneSecond[i] = original[i % original.size()];
    const auto start = std::chrono::steady_clock::now();
    process(oneSecond);
    const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - start).count();
    std::cout << "Character voice PCM: opt-out, invalid input, silence, short decay, DC, stereo isolation, "
        "PCM8/16 and selective resonance passed; one second mono 48 kHz processed in " << micros << " us\n";
}
