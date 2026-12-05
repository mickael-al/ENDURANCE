#include "glcore.hpp"
#include "MeteorTerrainSampler.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include "ComputeShader.hpp"
#include <algorithm>
#include <array>
#include <cmath>

namespace EnduranceMeteor
{
namespace
{
using ProceduralTerrain::MeshHandle;
using ProceduralTerrain::finiteFieldValue;
constexpr std::size_t MaximumQueries=8, MaximumJobs=256;
constexpr std::uint64_t MaximumTriangleTests=2000000;
struct alignas(16) GpuJob
{
    std::array<std::uint32_t,4> geometry{};
    std::array<float,4> origin{},direction{},metric{};
};
static_assert(sizeof(GpuJob)==64,"Meteor terrain ray GPU ABI");
using GpuHit=std::array<float,4>;
bool finite(const glm::dvec3& v)
{ return finiteFieldValue(v.x)&&finiteFieldValue(v.y)&&finiteFieldValue(v.z); }
bool normalize(TerrainRay& ray)
{
    if(!finite(ray.origin)||!finite(ray.direction)||!finiteFieldValue(ray.distance)
        ||ray.distance<=0 ||ray.distance>1e6)return false;
    const double length=glm::length(ray.direction);
    if(!finiteFieldValue(length)||length<1e-10)return false;
    ray.direction/=length;
    return true;
}
bool overlaps(const MeshHandle& mesh,const TerrainRay& ray,double& enter,double& leave)
{
    if(!mesh.vertexCount || mesh.slot==UINT32_MAX ||mesh.lod>30
        ||!finiteFieldValue(mesh.extent)||mesh.extent<=0)return false;
    const glm::dvec3 low=ProceduralTerrain::residentMeshOrigin(mesh),high=low+double(mesh.extent);
    enter=0;leave=ray.distance;
    for(unsigned axis=0;axis<3;++axis)
    {
        if(std::abs(ray.direction[axis])<1e-12)
        {
            if(ray.origin[axis]<low[axis]||ray.origin[axis]>high[axis])return false;
            continue;
        }
        double a=(low[axis]-ray.origin[axis])/ray.direction[axis];
        double b=(high[axis]-ray.origin[axis])/ray.direction[axis];
        if(a>b)std::swap(a,b);
        enter=(std::max)(enter,a);leave=(std::min)(leave,b);
        if(enter>leave)return false;
    }
    return true;
}
bool sameMesh(const MeshHandle& a,const MeshHandle& b)
{
    return a.slot==b.slot && a.generation==b.generation && a.firstVertex==b.firstVertex
        &&a.vertexCount==b.vertexCount &&a.baseChunkCoordinate==b.baseChunkCoordinate
        &&a.extent==b.extent &&a.lod==b.lod &&a.transitionMask==b.transitionMask;
}
struct ComputeState
{
    GLint program=0,storage=0;
    std::array<GLint,3> bindings{};
    std::array<GLint64,3> starts{},sizes{};
    ComputeState()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&storage);
        for(GLuint i=0;i<bindings.size();++i)
        {
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&bindings[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,i,&starts[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,i,&sizes[i]);
        }
    }
    ~ComputeState()
    {
        glUseProgram(program);
        for(GLuint i=0;i<bindings.size();++i)
            if(bindings[i]&&sizes[i]>0)glBindBufferRange(GL_SHADER_STORAGE_BUFFER,i,bindings[i],starts[i],sizes[i]);
            else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,bindings[i]);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,storage);
    }
};
}

struct MeteorTerrainSampler::Impl
{
    GLuint program=0,input=0,output=0;
    const GpuHit* mapped=nullptr;
    GLsync fence=nullptr;
    bool pending=false,abandoned=false;
    std::string error;
    struct Job { MeshHandle mesh;std::size_t query;double enter; };
    std::vector<Job> jobs;
    std::vector<GpuJob> upload;
    std::vector<TerrainRay> rays;
    std::array<bool,MaximumQueries> limited{};
    TerrainRayBatch batch;
    void clearBatch() noexcept
    {
        if(fence)glDeleteSync(fence);
        fence=nullptr;pending=abandoned=false;
        jobs.clear();upload.clear();rays.clear();
    }
};

bool meteorSurfaceAvailable(const std::vector<ProceduralTerrain::MeshHandle>& meshes,
    const glm::dvec3& surface,double tolerance) noexcept
{
    if(!finite(surface)||!finiteFieldValue(tolerance))return false;
    tolerance=std::clamp(tolerance,0.0,10.0);
    for(const auto& mesh:meshes)
    {
        if(!mesh.vertexCount||mesh.slot==UINT32_MAX||mesh.lod>30||!finiteFieldValue(mesh.extent)||mesh.extent<=0)continue;
        const auto origin=ProceduralTerrain::residentMeshOrigin(mesh);
        const auto point=surface-origin;
        if(point.x>=-tolerance&&point.y>=-tolerance&&point.z>=-tolerance
            &&point.x<=mesh.extent+tolerance&&point.y<=mesh.extent+tolerance&&point.z<=mesh.extent+tolerance)return true;
    }
    return false;
}
MeteorTerrainSampler::MeteorTerrainSampler():m(std::make_unique<Impl>()){}
MeteorTerrainSampler::~MeteorTerrainSampler(){shutdown();}
bool MeteorTerrainSampler::initialized()const noexcept{return m->program!=0;}
bool MeteorTerrainSampler::busy()const noexcept{return m->pending;}
const std::string& MeteorTerrainSampler::lastError()const noexcept{return m->error;}
bool MeteorTerrainSampler::initialize(const std::string& shaderPath,std::string& error)
{
    if(initialized())return true;
    Ge::ShaderCacheOptions cache;cache.enabled=true;
    Ge::ComputeShader shader(shaderPath,"","Meteor resident terrain rays",cache);
    if(!shader.isValid()){error=m->error=shader.getLastError();return false;}
    glCreateBuffers(1,&m->input);
    glNamedBufferStorage(m->input,MaximumJobs*sizeof(GpuJob),nullptr,GL_DYNAMIC_STORAGE_BIT);
    glCreateBuffers(1,&m->output);
    constexpr GLbitfield flags=GL_MAP_READ_BIT|GL_MAP_PERSISTENT_BIT|GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(m->output,MaximumJobs*sizeof(GpuHit),nullptr,flags);
    GLint64 inputSize=0,outputSize=0;
    glGetNamedBufferParameteri64v(m->input,GL_BUFFER_SIZE,&inputSize);
    glGetNamedBufferParameteri64v(m->output,GL_BUFFER_SIZE,&outputSize);
    if(inputSize!=MaximumJobs*sizeof(GpuJob)||outputSize!=MaximumJobs*sizeof(GpuHit))
    {shutdown();error=m->error="Unable to allocate meteor terrain ray buffers";return false;}
    m->mapped=static_cast<const GpuHit*>(glMapNamedBufferRange(m->output,0,MaximumJobs*sizeof(GpuHit),flags));
    if(!m->mapped){shutdown();error=m->error="Unable to map meteor terrain ray results";return false;}
    m->program=shader.takeProgram();m->jobs.reserve(MaximumJobs);m->upload.reserve(MaximumJobs);
    m->rays.reserve(MaximumQueries);m->batch.hits.reserve(MaximumQueries);m->error.clear();
    return true;
}
bool MeteorTerrainSampler::submit(unsigned vertexBuffer,const std::vector<MeshHandle>& published,
    const std::vector<TerrainRay>& rays,std::uint64_t token)
{
    if(m->pending&&m->abandoned){TerrainRayBatch ignored;poll(published,ignored);}
    if(m->pending||!initialized()||!vertexBuffer)return false;
    if(rays.empty()||rays.size()>MaximumQueries){m->error="Meteor ray batches require 1 to 8 trajectories";return false;}
    m->rays=rays;
    for(auto& ray:m->rays)if(!normalize(ray)){m->error="Invalid meteor trajectory ray";return false;}
    m->batch.token=token;m->batch.budgetLimited=false;m->limited={};
    m->batch.hits.assign(rays.size(),{});m->jobs.clear();m->upload.clear();m->error.clear();
    std::uint64_t triangles=0;
    for(std::size_t index=0;index<m->rays.size();++index)
    {
        const auto start=m->jobs.size();const auto triangleStart=triangles;
        for(const auto& mesh:published)
        {
            double enter=0,leave=0;
            if(!overlaps(mesh,m->rays[index],enter,leave))continue;
            const auto count=mesh.vertexCount/3;
            if(m->jobs.size()>=MaximumJobs||count>MaximumTriangleTests-triangles)
            {m->limited[index]=true;break;}
            const auto& ray=m->rays[index];
            const auto local=ray.origin+ray.direction*enter-ProceduralTerrain::residentMeshOrigin(mesh);
            GpuJob job;
            job.geometry={mesh.firstVertex,count,0,0};
            job.origin={float(local.x),float(local.y),float(local.z),0};
            job.direction={float(ray.direction.x),float(ray.direction.y),float(ray.direction.z),float(leave-enter)};
            job.metric={mesh.extent/65534.0f,(std::max)(.001f,mesh.extent*1e-6f),0,0};
            m->jobs.push_back({mesh,index,enter});m->upload.push_back(job);triangles+=count;
        }
        if(m->limited[index])
        {m->jobs.resize(start);m->upload.resize(start);triangles=triangleStart;m->batch.budgetLimited=true;}
    }
    m->pending=true;m->abandoned=false;
    if(m->jobs.empty())return true;
    ComputeState state;
    glNamedBufferSubData(m->input,0,m->upload.size()*sizeof(GpuJob),m->upload.data());
    glUseProgram(m->program);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,vertexBuffer);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,m->input);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,m->output);
    glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    glDispatchCompute(static_cast<GLuint>(m->jobs.size()),1,1);
    glMemoryBarrier(GL_CLIENT_MAPPED_BUFFER_BARRIER_BIT);
    m->fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
    if(!m->fence){m->clearBatch();m->error="Unable to fence meteor terrain rays";return false;}
    glFlush();return true;
}
bool MeteorTerrainSampler::poll(const std::vector<MeshHandle>& published,TerrainRayBatch& result)
{
    if(!m->pending)return false;
    if(m->fence)
    {
        const GLenum status=glClientWaitSync(m->fence,0,0);
        if(status==GL_TIMEOUT_EXPIRED)return false;
        if(status==GL_WAIT_FAILED)
        {
            m->error="Meteor terrain ray fence failed";const bool deliver=!m->abandoned;
            m->clearBatch();if(deliver)result=m->batch;return deliver;
        }
    }
    if(m->abandoned){m->clearBatch();return false;}
    for(std::size_t index=0;index<m->jobs.size();++index)
    {
        const auto& job=m->jobs[index];const GpuHit value=m->mapped[index];
        if(!finiteFieldValue(value[0])||!finiteFieldValue(value[1])||!finiteFieldValue(value[2])||!finiteFieldValue(value[3]))continue;
        const glm::vec3 normal(value[1],value[2],value[3]);
        if(glm::dot(normal,normal)<.5f)continue;
        const double distance=job.enter+double(value[0]);
        const auto& ray=m->rays[job.query];
        auto& hit=m->batch.hits[job.query];
        if(distance<0||distance>ray.distance+.01||(hit.available&&hit.distance<=distance))continue;
        hit.available=true;hit.distance=distance;hit.position=ray.origin+ray.direction*distance;
        hit.normal=normal;hit.lod=job.mesh.lod;
    }
    // Validate the complete ray, not just its selected hit: an unloaded near
    // mountain cannot silently turn into a hit on a farther still-loaded floor.
    for(std::size_t index=0;index<m->rays.size();++index)
    {
        if(m->limited[index])continue;
        std::size_t seen=0,expected=0;
        for(const auto& job:m->jobs)if(job.query==index)++expected;
        bool stale=false;
        for(const auto& mesh:published)
        {
            double enter=0,leave=0;if(!overlaps(mesh,m->rays[index],enter,leave))continue;
            ++seen;
            bool found=false;
            for(const auto& job:m->jobs)if(job.query==index&&sameMesh(job.mesh,mesh)){found=true;break;}
            if(!found){stale=true;break;}
        }
        if(stale||seen!=expected){m->batch.hits[index].available=false;m->batch.hits[index].stale=true;}
    }
    result=m->batch;m->clearBatch();return true;
}
void MeteorTerrainSampler::cancel()noexcept{m->abandoned=true;}
void MeteorTerrainSampler::shutdown()noexcept
{
    m->clearBatch();
    // Queued commands retain GL buffer storage; destruction never waits on GPU.
    if(m->mapped&&m->output)glUnmapNamedBuffer(m->output);
    m->mapped=nullptr;
    if(m->input)glDeleteBuffers(1,&m->input);
    if(m->output)glDeleteBuffers(1,&m->output);
    if(m->program)glDeleteProgram(m->program);
    m->input=m->output=m->program=0;
}
}
