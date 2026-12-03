#include "MeteoriteBakedAsset.hpp"
#include "ProceduralMeteoriteExport.hpp"
#include "hv/cpputil/json.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace EnduranceMeteorite;
using Json = nlohmann::json;
void check(bool good, const char* message) { if (!good) throw std::runtime_error(message); }
std::string read(const std::string& path)
{ std::ifstream f(path, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
void write(const std::string& path, const std::string& bytes)
{ std::ofstream f(path, std::ios::binary); f.write(bytes.data(), std::streamsize(bytes.size())); }
std::uint32_t word(const std::string& bytes, std::size_t offset)
{
    std::uint32_t result = 0;
    for (unsigned i = 0; i < 4; ++i) result |= std::uint32_t(std::uint8_t(bytes[offset + i])) << (8 * i);
    return result;
}
void word(std::string& bytes, std::size_t offset, std::uint32_t value)
{ for (unsigned i = 0; i < 4; ++i) bytes[offset + i] = char(value >> (8 * i)); }
std::string withDocument(const std::string& bytes, const Json& document)
{
    const auto oldLength = word(bytes, 12); std::string text = document.dump();
    while (text.size() % 4) text += ' ';
    std::string result = bytes.substr(0, 20) + text + bytes.substr(20 + oldLength);
    word(result, 8, std::uint32_t(result.size())); word(result, 12, std::uint32_t(text.size())); return result;
}
int main(int argc, char** argv)
{
    try
    {
        check(argc >= 2, "expected temporary directory");
        const auto path = std::string(argv[1]) + "/asset.glb";
        Params p; p.subdivisions = 4; p.seed = 1924; auto original = generate(p); std::string error;
        check(saveModel(original, path, error), error.c_str()); const auto good = read(path);
        Meteorite loaded; check(loadBakedMeteorite(path, loaded, error), error.c_str());
        check(loaded.params.seed == p.seed && loaded.params.diameter == p.diameter, "metadata lost");
        check(loaded.boundsMin == original.boundsMin && loaded.boundsMax == original.boundsMax, "authored metre bounds changed");
        for (unsigned lod = 0; lod < LodCount; ++lod)
        {
            check(loaded.lods[lod].indices == original.lods[lod].indices, "indices changed on load");
            check(loaded.lods[lod].vertices.size() == original.lods[lod].vertices.size(), "vertex count changed on load");
            for (std::size_t i = 0; i < loaded.lods[lod].vertices.size(); ++i)
            {
                const auto& a = loaded.lods[lod].vertices[i]; const auto& b = original.lods[lod].vertices[i];
                check(a.position == b.position && a.normal == b.normal && a.uv == b.uv && a.color == b.color, "attributes changed on load");
            }
        }
        const auto preserve = [&] { check(loaded.params.seed == p.seed && loaded.lods[0].indices == original.lods[0].indices, "failure altered previous asset"); };
        std::atomic_bool cancelled{true};
        check(!loadBakedMeteorite(path, loaded, error, &cancelled) && error.find("cancelled") != std::string::npos, "pre-cancel ignored"); preserve();
        write(path, "version https://git-lfs.github.com/spec/v1\noid sha256:00000000\nsize 133\n");
        check(!loadBakedMeteorite(path, loaded, error) && error.find("LFS") != std::string::npos, "LFS pointer not identified"); preserve();
        write(path, good.substr(0, good.size() - 3)); check(!loadBakedMeteorite(path, loaded, error), "truncated file accepted"); preserve();
        const auto document = Json::parse(good.substr(20, word(good, 12)));
        auto bad = document; bad["accessors"][0]["count"] = 999999999;
        write(path, withDocument(good, bad)); check(!loadBakedMeteorite(path, loaded, error), "oversized accessor accepted"); preserve();
        bad = document; bad["bufferViews"][0]["byteOffset"] = 2;
        write(path, withDocument(good, bad)); check(!loadBakedMeteorite(path, loaded, error), "misaligned accessor accepted"); preserve();
        bad = document; bad["nodes"][1]["mesh"] = 0;
        write(path, withDocument(good, bad)); check(!loadBakedMeteorite(path, loaded, error), "duplicate LOD mesh accepted"); preserve();
        bad = document; bad["nodes"][0]["translation"] = Json::array({1, 0, 0});
        write(path, withDocument(good, bad)); check(!loadBakedMeteorite(path, loaded, error), "unhandled transform accepted"); preserve();
        auto bytes = good; word(bytes, 28 + word(good, 12), 0x7fc00000u);
        write(path, bytes); check(!loadBakedMeteorite(path, loaded, error), "nonfinite vertex accepted"); preserve();
        bytes = good;
        const auto primitive = document["meshes"][0]["primitives"][0];
        const auto accessor = document["accessors"][primitive["indices"].get<unsigned>()];
        const auto view = document["bufferViews"][accessor["bufferView"].get<unsigned>()];
        word(bytes, 28 + word(good, 12) + view["byteOffset"].get<unsigned>(), 0xffffffffu);
        write(path, bytes); check(!loadBakedMeteorite(path, loaded, error), "out-of-bounds index accepted"); preserve();
        unsigned real = 0;
        for (int i = 2; i < argc; ++i)
        {
            check(loadBakedMeteorite(argv[i], loaded, error), error.c_str());
            for (const auto& lod : loaded.lods) check(!lod.vertices.empty() && !lod.indices.empty(), "actual asset missing LOD");
            ++real;
        }
        std::cout << "PASS baked meteorite: exact three-LOD roundtrip, bounded/aligned reads, malformed/nonfinite input, cancellation, preserved output and " << real << " authored assets\n";
        return 0;
    }
    catch (const std::exception& e) { std::cerr << "FAIL " << e.what() << '\n'; return 1; }
}
