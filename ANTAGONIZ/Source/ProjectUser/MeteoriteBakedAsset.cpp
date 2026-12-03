#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "MeteoriteBakedAsset.hpp"
#include "hv/cpputil/json.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace EnduranceMeteorite
{
namespace
{
using Json = nlohmann::json;
constexpr std::size_t MaxFileBytes = 128ull * 1024 * 1024;
constexpr std::size_t MaxJsonBytes = 1024 * 1024;
constexpr std::size_t MaxVertices = 170000, MaxIndices = 1000000;
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
void cancellation(const std::atomic_bool* cancel)
{ require(!cancel || !cancel->load(std::memory_order_relaxed), "Meteorite loading cancelled."); }
bool finite(float value)
{
    std::uint32_t bits; std::memcpy(&bits, &value, sizeof bits);
    return (bits & 0x7f800000u) != 0x7f800000u;
}
std::uint32_t u32(const std::uint8_t* p)
{ return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24); }
std::size_t integer(const Json& value, std::size_t maximum, const char* message)
{
    require(value.is_number_integer(), message);
    if (value.is_number_unsigned())
    { const auto n = value.get<std::uint64_t>(); require(n <= maximum, message); return std::size_t(n); }
    const auto n = value.get<std::int64_t>();
    require(n >= 0 && std::uint64_t(n) <= maximum, message); return std::size_t(n);
}
std::size_t index(const Json& value, const Json& array)
{
    require(array.is_array() && !array.empty(), "Missing meteorite GLB array.");
    return integer(value, array.size() - 1, "Meteorite GLB reference out of bounds.");
}
float number(const Json& value)
{
    require(value.is_number(), "Expected numeric meteorite attribute.");
    const auto n = value.get<double>();
    require(n >= -double((std::numeric_limits<float>::max)()) && n <= double((std::numeric_limits<float>::max)()),
        "Nonfinite or oversized meteorite attribute.");
    const float f = float(n); require(finite(f), "Nonfinite meteorite attribute."); return f;
}
glm::vec3 vector3(const Json& value)
{
    require(value.is_array() && value.size() == 3, "Expected meteorite three-component vector.");
    return {number(value[0]), number(value[1]), number(value[2])};
}
void read(std::ifstream& file, void* destination, std::size_t length, const std::atomic_bool* cancel)
{
    auto* out = static_cast<char*>(destination);
    while (length)
    {
        cancellation(cancel);
        const auto batch = (std::min)(length, std::size_t(1024 * 1024));
        file.read(out, std::streamsize(batch));
        require(std::size_t(file.gcount()) == batch, "Truncated meteorite GLB.");
        out += batch; length -= batch;
    }
}
struct Accessor
{
    const std::uint8_t* data = nullptr;
    std::size_t count = 0, stride = 0;
    float f(std::size_t element, unsigned component) const
    {
        const auto bits = u32(data + element * stride + component * 4);
        float result; std::memcpy(&result, &bits, sizeof result);
        require(finite(result), "Nonfinite meteorite vertex."); return result;
    }
    std::uint32_t id(std::size_t element) const { return u32(data + element * stride); }
};
struct Reader
{
    Json document;
    std::vector<std::uint8_t> binary;
    const std::atomic_bool* cancel = nullptr;
    Accessor accessor(const Json& id, const char* type, unsigned componentType, unsigned components, std::size_t limit) const
    {
        const auto& arrays = document.at("accessors"); const auto& a = arrays[index(id, arrays)];
        require(!a.contains("sparse") && !a.value("normalized", false) && a.at("type") == type &&
            a.at("componentType") == componentType, "Unsupported meteorite accessor layout.");
        const auto count = integer(a.at("count"), limit, "Oversized meteorite accessor.");
        require(count > 0, "Empty meteorite accessor.");
        const auto& views = document.at("bufferViews"); const auto& v = views[index(a.at("bufferView"), views)];
        require(v.at("buffer") == 0, "Meteorite must use one embedded buffer.");
        const auto start = integer(v.value("byteOffset", Json(0)), binary.size(), "Invalid meteorite view offset.");
        const auto size = integer(v.at("byteLength"), binary.size() - start, "Invalid meteorite view length.");
        const auto offset = integer(a.value("byteOffset", Json(0)), size, "Invalid meteorite accessor offset.");
        const std::size_t bytes = 4 * components;
        const auto stride = integer(v.value("byteStride", Json(bytes)), 252, "Invalid meteorite stride.");
        require(stride >= bytes && stride % 4 == 0 && (start + offset) % 4 == 0, "Misaligned meteorite accessor.");
        require(bytes <= size - offset && count - 1 <= (size - offset - bytes) / stride,
            "Meteorite accessor exceeds buffer view.");
        return {binary.data() + start + offset, count, stride};
    }
    Params params(const Json& p) const
    {
        Params result;
        result.seed = std::uint32_t(integer(p.at("seed"), 0xffffffffu, "Invalid meteorite seed."));
        result.subdivisions = int(integer(p.at("subdivisions"), 7, "Invalid meteorite subdivisions."));
        result.noiseOctaves = int(integer(p.at("noiseOctaves"), 16, "Invalid meteorite octaves."));
        result.craterCount = int(integer(p.at("craterCount"), 128, "Invalid meteorite crater count."));
#define READ_SCALAR(name) result.name = number(p.at(#name))
        READ_SCALAR(diameter); READ_SCALAR(elongation); READ_SCALAR(fractureStrength);
        READ_SCALAR(erosionStrength); READ_SCALAR(craterStrength);
#undef READ_SCALAR
        result.rockLow = vector3(p.at("rockLow")); result.rockHigh = vector3(p.at("rockHigh"));
        require(result.diameter > 0 && result.diameter <= 100000 && result.subdivisions >= 4,
            "Invalid meteorite dimensions.");
        return result;
    }
    Mesh mesh(std::size_t id) const
    {
        cancellation(cancel);
        const auto& primitives = document.at("meshes")[id].at("primitives");
        require(primitives.is_array() && primitives.size() == 1, "Expected one primitive per meteorite LOD.");
        const auto& p = primitives[0]; require(p.value("mode", 4) == 4, "Meteorite must contain triangles.");
        const auto& attrs = p.at("attributes");
        const auto pos = accessor(attrs.at("POSITION"), "VEC3", 5126, 3, MaxVertices);
        const auto normal = accessor(attrs.at("NORMAL"), "VEC3", 5126, 3, MaxVertices);
        const auto uv = accessor(attrs.at("TEXCOORD_0"), "VEC2", 5126, 2, MaxVertices);
        const auto color = accessor(attrs.at("COLOR_0"), "VEC4", 5126, 4, MaxVertices);
        const auto ids = accessor(p.at("indices"), "SCALAR", 5125, 1, MaxIndices);
        require(pos.count == normal.count && pos.count == uv.count && pos.count == color.count && ids.count % 3 == 0,
            "Inconsistent meteorite attributes.");
        Mesh result; result.vertices.resize(pos.count); result.indices.resize(ids.count);
        result.boundsMin = glm::vec3((std::numeric_limits<float>::max)()); result.boundsMax = -result.boundsMin;
        for (std::size_t i = 0; i < pos.count; ++i)
        {
            if ((i & 4095) == 0) cancellation(cancel);
            auto& v = result.vertices[i];
            for (unsigned c = 0; c < 3; ++c) { v.position[c] = pos.f(i, c); v.normal[c] = normal.f(i, c); }
            v.uv = {uv.f(i, 0), uv.f(i, 1)};
            const auto n2 = glm::dot(v.normal, v.normal);
            require(finite(n2) && n2 > .98f && n2 < 1.02f, "Meteorite normals must be normalized.");
            for (unsigned c = 0; c < 4; ++c)
            { v.color[c] = color.f(i, c); require(v.color[c] >= 0 && v.color[c] <= 1, "Invalid meteorite color."); }
            result.boundsMin = glm::min(result.boundsMin, v.position); result.boundsMax = glm::max(result.boundsMax, v.position);
        }
        for (std::size_t i = 0; i < ids.count; ++i)
        {
            if ((i & 16383) == 0) cancellation(cancel);
            result.indices[i] = ids.id(i); require(result.indices[i] < pos.count, "Meteorite triangle index out of bounds.");
        }
        return result;
    }
    Meteorite decode() const
    {
        require(document.at("asset").at("version") == "2.0" && !document.contains("skins"), "Unsupported meteorite GLB.");
        const auto& extras = document.at("extras");
        require(extras.at("enduranceMeteoriteVersion") == 1 && extras.at("units") == "metres", "Unsupported meteorite recipe.");
        const auto& lodNodes = extras.at("lodNodes"); const auto& nodes = document.at("nodes"); const auto& meshes = document.at("meshes");
        require(lodNodes.is_array() && lodNodes.size() == LodCount && nodes.is_array() && nodes.size() == LodCount &&
            meshes.is_array() && meshes.size() == LodCount, "Expected three meteorite LODs.");
        Meteorite result; result.params = params(extras.at("parameters"));
        result.boundsMin = glm::vec3((std::numeric_limits<float>::max)()); result.boundsMax = -result.boundsMin;
        std::unordered_set<std::size_t> usedNodes, usedMeshes;
        for (std::size_t lod = 0; lod < LodCount; ++lod)
        {
            const auto nodeID = index(lodNodes[lod], nodes); const auto& node = nodes[nodeID];
            require(usedNodes.insert(nodeID).second && node.at("extras").at("lod") == lod &&
                !node.contains("matrix") && !node.contains("translation") && !node.contains("rotation") &&
                !node.contains("scale") && !node.contains("skin") && !node.contains("children"), "Unsupported meteorite node transform or LOD.");
            const auto meshID = index(node.at("mesh"), meshes);
            require(usedMeshes.insert(meshID).second, "Meteorite LODs cannot share one mesh.");
            result.lods[lod] = mesh(meshID);
            result.boundsMin = glm::min(result.boundsMin, result.lods[lod].boundsMin);
            result.boundsMax = glm::max(result.boundsMax, result.lods[lod].boundsMax);
        }
        const auto extent = result.boundsMax - result.boundsMin;
        require(extent.x > .00001f && extent.y > .00001f && extent.z > .00001f &&
            finite(extent.x) && finite(extent.y) && finite(extent.z), "Degenerate meteorite bounds.");
        cancellation(cancel); return result;
    }
};
}

bool loadBakedMeteorite(const std::string& path, Meteorite& output, std::string& error, const std::atomic_bool* cancel)
{
    try
    {
        cancellation(cancel);
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        require(bool(file), "Cannot open baked meteorite GLB."); const auto length = file.tellg();
        require(length >= 28 && length <= std::streamoff(MaxFileBytes), "Invalid or oversized meteorite GLB file.");
        file.seekg(0); std::array<std::uint8_t, 12> header{}; read(file, header.data(), header.size(), cancel);
        if (std::memcmp(header.data(), "version http", 12) == 0)
            throw std::runtime_error("Meteorite is a Git LFS pointer. Run git lfs pull to download the baked GLB.");
        require(u32(header.data()) == 0x46546c67u && u32(header.data() + 4) == 2 && u32(header.data() + 8) == std::uint32_t(length),
            "Invalid meteorite GLB header or length.");
        std::array<std::uint8_t, 8> chunk{}; read(file, chunk.data(), chunk.size(), cancel);
        const auto jsonLength = u32(chunk.data());
        require(u32(chunk.data() + 4) == 0x4e4f534au && jsonLength > 0 && jsonLength <= MaxJsonBytes &&
            jsonLength % 4 == 0 && std::size_t(jsonLength) <= std::size_t(length) - 28, "Invalid meteorite JSON chunk.");
        std::string text(jsonLength, ' '); read(file, text.data(), text.size(), cancel);
        Reader reader; reader.cancel = cancel; reader.document = Json::parse(text);
        read(file, chunk.data(), chunk.size(), cancel); const auto binaryLength = u32(chunk.data());
        require(u32(chunk.data() + 4) == 0x004e4942u && binaryLength % 4 == 0 &&
            std::size_t(binaryLength) == std::size_t(length) - 28 - jsonLength, "Invalid meteorite binary chunk.");
        const auto& buffers = reader.document.at("buffers");
        require(buffers.is_array() && buffers.size() == 1 && !buffers[0].contains("uri"), "Expected one embedded meteorite buffer.");
        const auto usedBytes = integer(buffers[0].at("byteLength"), binaryLength, "Invalid embedded meteorite buffer length.");
        require(binaryLength - usedBytes < 4, "Invalid meteorite binary padding.");
        reader.binary.resize(binaryLength); read(file, reader.binary.data(), reader.binary.size(), cancel); reader.binary.resize(usedBytes);
        auto result = reader.decode(); output = std::move(result); error.clear(); return true;
    }
    catch (const std::exception& exception) { error = exception.what(); return false; }
}
}
