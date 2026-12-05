#include "glcore.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include "ComputeShader.hpp"
#include <glm/geometric.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace ProceduralTerrain
{
namespace
{
constexpr std::size_t MaximumQueries = 16, MaximumJobs = 256;
constexpr std::uint64_t MaximumTriangleTests = 2000000;
struct alignas(16) GpuJob
{
    std::array<std::uint32_t, 4> geometry{};
    std::array<float, 4> point{}, metric{};
};
static_assert(sizeof(GpuJob) == 48, "Resident surface query GPU ABI");
using GpuHit = std::array<float, 4>;

bool valid(const ResidentSurfaceQuery& q) noexcept
{
    return finiteFieldValue(q.xz.x) && finiteFieldValue(q.xz.y)
        && finiteFieldValue(q.minimumHeight) && finiteFieldValue(q.maximumHeight)
        && q.minimumHeight <= q.maximumHeight;
}
struct ComputeState
{
    GLint program = 0, storage = 0;
    std::array<GLint, 3> bindings{};
    std::array<GLint64, 3> starts{}, sizes{};
    ComputeState()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
        for (GLuint i = 0; i < bindings.size(); ++i)
        {
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, i, &bindings[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, i, &starts[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, i, &sizes[i]);
        }
    }
    ~ComputeState()
    {
        glUseProgram(program);
        for (GLuint i = 0; i < bindings.size(); ++i)
            if (bindings[i] && sizes[i] > 0)
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER, i, bindings[i], starts[i], sizes[i]);
            else glBindBufferBase(GL_SHADER_STORAGE_BUFFER, i, bindings[i]);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, storage);
    }
};
}

struct ResidentSurfaceSampler::Impl
{
    GLuint program = 0, input = 0, output = 0;
    const GpuHit* mapped = nullptr;
    GLsync fence = nullptr;
    bool pending = false, abandoned = false;
    std::string error;
    struct Job { MeshHandle mesh; std::size_t query; };
    std::vector<Job> jobs;
    std::vector<GpuJob> upload;
    std::vector<ResidentSurfaceQuery> queries;
    ResidentSurfaceBatch batch;

    void clearBatch() noexcept
    {
        if (fence) glDeleteSync(fence);
        fence = nullptr;
        pending = abandoned = false;
        jobs.clear(); upload.clear(); queries.clear();
    }
};

ResidentSurfaceSampler::ResidentSurfaceSampler() : m(std::make_unique<Impl>()) {}
ResidentSurfaceSampler::~ResidentSurfaceSampler() { shutdown(); }
bool ResidentSurfaceSampler::initialized() const noexcept { return m->program != 0; }
bool ResidentSurfaceSampler::busy() const noexcept { return m->pending; }
const std::string& ResidentSurfaceSampler::lastError() const noexcept { return m->error; }

bool ResidentSurfaceSampler::initialize(const std::string& shaderPath, std::string& error)
{
    if (initialized()) return true;
    Ge::ShaderCacheOptions cache;
    cache.enabled = true;
    Ge::ComputeShader shader(shaderPath, "", "Resident terrain foot probes", cache);
    if (!shader.isValid()) { error = m->error = shader.getLastError(); return false; }
    glCreateBuffers(1, &m->input);
    glNamedBufferStorage(m->input, MaximumJobs * sizeof(GpuJob), nullptr, GL_DYNAMIC_STORAGE_BIT);
    glCreateBuffers(1, &m->output);
    constexpr GLbitfield flags = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(m->output, MaximumJobs * sizeof(GpuHit), nullptr, flags);
    GLint64 inputSize = 0, outputSize = 0;
    glGetNamedBufferParameteri64v(m->input, GL_BUFFER_SIZE, &inputSize);
    glGetNamedBufferParameteri64v(m->output, GL_BUFFER_SIZE, &outputSize);
    if (inputSize != MaximumJobs * sizeof(GpuJob) || outputSize != MaximumJobs * sizeof(GpuHit))
    {
        shutdown();
        error = m->error = "Unable to allocate sparse terrain probe buffers";
        return false;
    }
    m->mapped = static_cast<const GpuHit*>(glMapNamedBufferRange(m->output, 0,
        MaximumJobs * sizeof(GpuHit), flags));
    if (!m->mapped)
    {
        shutdown();
        error = m->error = "Unable to map sparse terrain probe results";
        return false;
    }
    m->program = shader.takeProgram();
    m->jobs.reserve(MaximumJobs); m->upload.reserve(MaximumJobs);
    m->queries.reserve(MaximumQueries);
    m->error.clear();
    return true;
}

bool ResidentSurfaceSampler::submit(unsigned vertexBuffer, const std::vector<MeshHandle>& published,
    const std::vector<ResidentSurfaceQuery>& queries, std::uint64_t token)
{
    if (m->pending && m->abandoned)
    {
        ResidentSurfaceBatch ignored;
        poll(published, ignored);
    }
    if (m->pending || !initialized() || !vertexBuffer) return false;
    if (queries.empty() || queries.size() > MaximumQueries)
    { m->error = "Resident terrain probe batches require 1 to 16 points"; return false; }
    for (const auto& query : queries) if (!valid(query))
    { m->error = "Invalid resident terrain surface query"; return false; }
    m->queries = queries;
    m->batch.token = token; m->batch.budgetLimited = false;
    m->batch.hits.assign(queries.size(), {});
    m->jobs.clear(); m->upload.clear(); m->error.clear();
    std::uint64_t triangles = 0;
    for (std::size_t index = 0; index < queries.size(); ++index)
    {
        const auto start = m->jobs.size();
        const auto triangleStart = triangles;
        bool limited = false;
        for (const auto& mesh : published)
        {
            if (!residentSurfaceOverlaps(mesh, queries[index])) continue;
            const auto count = mesh.vertexCount / 3;
            if (m->jobs.size() >= MaximumJobs || count > MaximumTriangleTests - triangles)
            { limited = true; break; }
            const glm::dvec3 origin = residentMeshOrigin(mesh);
            const auto& q = queries[index];
            GpuJob job;
            job.geometry = {mesh.firstVertex, count, 0, 0};
            job.point = {float(q.xz.x - origin.x), float(q.xz.y - origin.z),
                float((std::max)(q.minimumHeight - origin.y, 0.0)),
                float((std::min)(q.maximumHeight - origin.y, double(mesh.extent)))};
            job.metric[0] = mesh.extent / 65534.0f;
            m->jobs.push_back({mesh, index}); m->upload.push_back(job);
            triangles += count;
        }
        if (limited)
        {
            m->jobs.resize(start); m->upload.resize(start); triangles = triangleStart;
            m->batch.budgetLimited = true;
        }
    }
    m->pending = true; m->abandoned = false;
    // Empty/unloaded requests still return a completed batch of unavailable
    // hits; never invent a sea-level/zero-height fallback.
    if (m->jobs.empty()) return true;
    ComputeState state;
    glNamedBufferSubData(m->input, 0, m->upload.size() * sizeof(GpuJob), m->upload.data());
    glUseProgram(m->program);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, vertexBuffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, m->input);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, m->output);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glDispatchCompute(static_cast<GLuint>(m->jobs.size()), 1, 1);
    glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
    m->fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!m->fence)
    {
        m->clearBatch();
        m->error = "Unable to fence resident terrain surface query";
        return false;
    }
    // Submission only, never a wait. Also makes probes progress in an editor
    // window without swaps. One flush per low-rate batch, not per foot/chunk.
    glFlush();
    return true;
}

bool ResidentSurfaceSampler::poll(const std::vector<MeshHandle>& published, ResidentSurfaceBatch& result)
{
    if (!m->pending) return false;
    if (m->fence)
    {
        const GLenum status = glClientWaitSync(m->fence, 0, 0);
        if (status == GL_TIMEOUT_EXPIRED) return false;
        if (status == GL_WAIT_FAILED)
        {
            m->error = "Resident terrain surface query fence failed";
            const bool deliver = !m->abandoned;
            m->clearBatch();
            if (deliver) result = m->batch;
            return deliver;
        }
    }
    if (m->abandoned) { m->clearBatch(); return false; }
    for (std::size_t index = 0; index < m->jobs.size(); ++index)
    {
        const auto& job = m->jobs[index];
        const GpuHit value = m->mapped[index];
        if (!finiteFieldValue(value[0]) || !finiteFieldValue(value[1])
            || !finiteFieldValue(value[2]) || !finiteFieldValue(value[3])) continue;
        const glm::vec3 normal(value[1], value[2], value[3]);
        if (glm::dot(normal, normal) < 0.5f) continue;
        const auto& query = m->queries[job.query];
        const double height = residentMeshOrigin(job.mesh).y + double(value[0]);
        auto& hit = m->batch.hits[job.query];
        if (hit.available && hit.position.y >= height) continue;
        hit.available = true;
        hit.position = {query.xz.x, height, query.xz.y};
        hit.normal = normal; hit.lod = job.mesh.lod;
    }
    for (std::size_t index = 0; index < m->batch.hits.size(); ++index)
    {
        auto& hit = m->batch.hits[index];
        if (!hit.available) continue;
        // A terrain LOD handover may retire the original handle while this
        // tiny readback is in flight. Accept its immutable-field height only
        // when a published replacement still covers that same world point.
        // Check AFTER choosing the top hit: an unloaded roof must not silently
        // change into an available cave floor hundreds of metres below.
        const ResidentSurfaceQuery coverage{m->queries[index].xz, hit.position.y - 0.01, hit.position.y + 0.01};
        if (!residentSurfaceAvailable(published, coverage)) hit.available = false;
    }
    result = m->batch;
    m->clearBatch();
    return true;
}

void ResidentSurfaceSampler::cancel() noexcept { m->abandoned = true; }
void ResidentSurfaceSampler::shutdown() noexcept
{
    m->clearBatch();
    // GL retains referenced buffers until queued commands complete; unmapping
    // and deletion do not require a render-thread wait or glFinish.
    if (m->mapped && m->output) glUnmapNamedBuffer(m->output);
    m->mapped = nullptr;
    if (m->input) glDeleteBuffers(1, &m->input);
    if (m->output) glDeleteBuffers(1, &m->output);
    if (m->program) glDeleteProgram(m->program);
    m->input = m->output = m->program = 0;
}
}
