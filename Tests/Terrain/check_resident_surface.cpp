#include "glcore.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace ProceduralTerrain;
namespace
{
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
void close(double a, double b, double tolerance, const char* message)
{ require(std::abs(a - b) <= tolerance, message); }
void vertex(std::vector<std::uint32_t>& data, float x, float y, float z)
{
    auto quantize = [](float v) { return std::uint32_t(std::lround(v * 65534.0f / 64.0f)); };
    data.push_back(quantize(x) | (quantize(y) << 16u));
    data.push_back(quantize(z)); data.push_back(0);
}
void plane(std::vector<std::uint32_t>& data, float height, float slope = 0.0f)
{
    vertex(data, 0,height,0); vertex(data, 32,height + slope*32,0); vertex(data, 0,height,32);
    vertex(data, 32,height + slope*32,0); vertex(data, 32,height + slope*32,32); vertex(data, 0,height,32);
}
MeshHandle mesh(std::uint32_t first = 0)
{
    MeshHandle value;
    value.slot = first / 6; value.generation = 1;
    value.firstVertex = first; value.vertexCount = 6; value.extent = 64;
    return value;
}
ResidentSurfaceBatch finish(ResidentSurfaceSampler& sampler, const std::vector<MeshHandle>& visible)
{
    ResidentSurfaceBatch result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!sampler.poll(visible, result))
    {
        require(std::chrono::steady_clock::now() < deadline, "Probe fence did not finish");
        std::this_thread::yield();
    }
    require(glGetError() == GL_NO_ERROR, "OpenGL error after probe");
    return result;
}
}

extern "C" int terrain_resident_surface_tests(const char* shader)
{
    GLuint geometry = 0, borrowed = 0;
    try
    {
        glewExperimental = GL_TRUE; glewInit(); while (glGetError() != GL_NO_ERROR) {}
        std::vector<std::uint32_t> data;
        plane(data, 10); plane(data, 30); plane(data, 8, 0.25f);
        glCreateBuffers(1, &geometry);
        glNamedBufferStorage(geometry, data.size() * sizeof(std::uint32_t), data.data(), 0);
        glCreateBuffers(1, &borrowed);
        glNamedBufferStorage(borrowed, 1024, nullptr, 0);
        for (GLuint i = 0; i < 3; ++i) glBindBufferRange(GL_SHADER_STORAGE_BUFFER, i, borrowed, 256, 256);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, geometry);
        ResidentSurfaceSampler sampler;
        std::string error;
        require(sampler.initialize(shader, error), error.c_str());
        std::vector<MeshHandle> visible{mesh(0), mesh(6)};
        std::vector<ResidentSurfaceQuery> queries{{{8,8}}, {{48,48}}, {{80,80}}, {{8,8}, 40,60}};
        require(sampler.submit(geometry, visible, queries, 77), "Submit failed");
        require(!sampler.submit(geometry, visible, queries, 78), "Allowed buffer reuse while busy");
        for (GLuint i = 0; i < 3; ++i)
        {
            GLint binding = 0; GLint64 start = 0, size = 0;
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, i, &binding);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, i, &start);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, i, &size);
            require(GLuint(binding) == borrowed && start == 256 && size == 256, "Probe leaked indexed GL state");
        }
        GLint generic = 0; glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &generic);
        require(GLuint(generic) == geometry, "Probe leaked generic GL state");
        auto result = finish(sampler, visible);
        require(result.token == 77 && result.hits.size() == 4, "Probe delivery identity");
        require(result.hits[0].available && !result.hits[1].available
            && !result.hits[2].available && !result.hits[3].available, "Missing columns became ground");
        close(result.hits[0].position.y, 30, 0.002, "Did not choose top floor");
        close(result.hits[0].normal.y, 1, 0.001, "Wrong plane normal");

        visible = {mesh(12)};
        require(sampler.submit(geometry, visible, {{{8,8}}}, 2), "Slope submit");
        result = finish(sampler, visible);
        close(result.hits[0].position.y, 10, 0.002, "Sloping contact height");
        require(result.hits[0].normal.x < -0.24f && result.hits[0].normal.y > 0.96f, "Sloping normal");

        // Same immutable surface can change LOD/allocation while fence is in flight.
        require(sampler.submit(geometry, visible, {{{8,8}}}, 3), "LOD submit");
        auto replacement = visible; replacement[0].generation += 10; replacement[0].slot += 30;
        result = finish(sampler, replacement);
        require(result.hits[0].available, "Valid LOD handover invalidated probe");
        require(sampler.submit(geometry, visible, {{{8,8}}}, 4), "Unload submit");
        result = finish(sampler, {});
        require(!result.hits[0].available, "Unloaded terrain returned a foot support");

        // Never substitute a still-loaded lower floor when the sampled roof
        // disappears while the request is in flight.
        visible = {mesh(0), mesh(6)};
        visible[1].baseChunkCoordinate[1] = 1;
        require(sampler.submit(geometry, visible, {{{8,8}}}, 40), "Stacked-chunk submit");
        result = finish(sampler, {visible.front()});
        require(!result.hits[0].available, "An unloaded roof silently became a lower floor");

        // World conversion remains accurate far beyond float unit precision.
        visible = {mesh(0)};
        visible[0].baseChunkCoordinate = {16777216, -1000, -16777216};
        const double far = 1073741824.0;
        require(sampler.submit(geometry, visible, {{{far + 8, -far + 8}, -64000,-63936}}, 5), "Large-world submit");
        result = finish(sampler, visible);
        require(result.hits[0].available, "Lost far-world surface");
        close(result.hits[0].position.x, far + 8, 1e-8, "Lost far-world X precision");
        close(result.hits[0].position.y, -63990, 0.002, "Lost far-world Y precision");

        visible = {mesh(0)};
        require(sampler.submit(geometry, visible, {{{8,8}}}, 6), "Cancel submit");
        sampler.cancel();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (sampler.busy())
        {
            require(!sampler.poll(visible, result), "Cancelled query was delivered");
            require(std::chrono::steady_clock::now() < deadline, "Cancellation never retired");
            std::this_thread::yield();
        }
        require(sampler.submit(geometry, visible, {{{8,8}}}, 60), "Restart submit");
        sampler.cancel();
        while (!sampler.submit(geometry, visible, {{{8,8}}}, 61))
        {
            require(std::chrono::steady_clock::now() < deadline, "Stopped consumer prevented later reuse");
            std::this_thread::yield();
        }
        result = finish(sampler, visible);
        require(result.token == 61 && result.hits[0].available, "Abandoned batch leaked into new event");
        visible[0].vertexCount = 6000003;
        require(sampler.submit(geometry, visible, {{{8,8}}}, 7), "Budget submit");
        result = finish(sampler, visible);
        require(result.budgetLimited && !result.hits[0].available, "Oversized partial column became valid");
        require(!sampler.submit(geometry, visible,
            {{{std::numeric_limits<double>::quiet_NaN(),8}}}, 8), "Accepted NaN query");
        require(!sampler.submit(geometry, visible, std::vector<ResidentSurfaceQuery>(17), 9), "Unbounded batch");
        sampler.shutdown();
        glDeleteBuffers(1, &geometry); glDeleteBuffers(1, &borrowed);
        std::cout << "Resident terrain sparse GPU probes: heights, normals, missing terrain, LOD, cancellation, budgets, far coordinates, GL state OK\n";
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        if (geometry) glDeleteBuffers(1, &geometry);
        if (borrowed) glDeleteBuffers(1, &borrowed);
        return 1;
    }
}
