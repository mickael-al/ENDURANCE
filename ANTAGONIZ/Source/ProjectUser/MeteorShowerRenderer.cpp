#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "glcore.hpp"
#include "MeteorShowerRenderer.hpp"
#include "CameraRelativeModelFrame.hpp"
#include "PointeurClass.hpp"
#include "Empty.hpp"
#include "Camera.hpp"
#include "Lights.hpp"
#include "GraphiquePipeline.hpp"
#include "CustomRenderer.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <stdexcept>

namespace EnduranceMeteor
{
namespace
{
constexpr unsigned BucketCount=9;
struct PackedVertex { glm::vec3 position,normal,color; };
struct PackedInstance { glm::mat4 model;glm::vec4 presentation; };
static_assert(sizeof(PackedVertex)==36 && sizeof(PackedInstance)==80,"Meteor GPU layout");
std::string resource(const char* path)
{
    const std::string p(path);
    if(std::filesystem::exists(p))return p;
    if(p.rfind("../",0)==0&&std::filesystem::exists(p.substr(3)))return p.substr(3);
    return p;
}
bool finite(const glm::dvec3& p)
{ return Ge::finiteShadowCoordinate(p.x)&&Ge::finiteShadowCoordinate(p.y)&&Ge::finiteShadowCoordinate(p.z); }
bool valid(const Instance& p)
{
    return p.id&&p.variant<VariantCount&&finite(p.position)&&
        Ge::finiteShadowCoordinate(p.diameter)&&p.diameter>0&&p.diameter<=10000&&
        Ge::finiteShadowCoordinate(p.visibility)&&p.visibility>0&&
        Ge::finiteShadowCoordinate(p.heat)&&Ge::finiteShadowCoordinate(p.rotation.x)&&
        Ge::finiteShadowCoordinate(p.rotation.y)&&Ge::finiteShadowCoordinate(p.rotation.z)&&
        Ge::finiteShadowCoordinate(p.rotation.w)&&
        Ge::finiteShadowCoordinate(glm::dot(p.rotation,p.rotation))&&glm::dot(p.rotation,p.rotation)>.00001f;
}
bool same(const Instance& a,const Instance& b)
{
    return a.id==b.id&&a.variant==b.variant&&a.position==b.position&&a.rotation==b.rotation&&
        a.diameter==b.diameter&&a.visibility==b.visibility&&a.heat==b.heat;
}
bool inFrustum(const glm::mat4& clip,const glm::vec3& centre,float radius)
{
    const auto rows=glm::transpose(clip);
    for(int axis=0;axis<3;++axis)for(int side=-1;side<=1;side+=2)
    {
        const glm::vec4 plane=rows[3]+rows[axis]*float(side);
        if(glm::dot(plane,glm::vec4(centre,1))<-radius*glm::length(glm::vec3(plane)))return false;
    }
    return true;
}
unsigned selectLod(float relativeDistance,unsigned previous)
{
    // Scale-aware hysteresis. A giant retains detail farther away than a small
    // fragment; changing the camera does not trigger geometry regeneration.
    if(previous==0)return relativeDistance>7.0f?(relativeDistance>20.0f?2u:1u):0u;
    if(previous==1)return relativeDistance<5.5f?0u:(relativeDistance>20.0f?2u:1u);
    return relativeDistance<5.5f?0u:(relativeDistance<17.0f?1u:2u);
}
struct RestoreBindings
{
    GLint program=0,vao=0,generic=0;
    std::array<GLint,2> names{};
    std::array<GLint64,2> starts{},sizes{};
    static constexpr std::array<GLuint,2> slots{{4,7}};
    RestoreBindings()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        for(unsigned i=0;i<slots.size();++i)
        {
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,slots[i],&names[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,slots[i],&starts[i]);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,slots[i],&sizes[i]);
        }
    }
    ~RestoreBindings()
    {
        glUseProgram(GLuint(program));glBindVertexArray(GLuint(vao));
        for(unsigned i=0;i<slots.size();++i)
            if(names[i]&&sizes[i]>0)
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER,slots[i],GLuint(names[i]),
                    GLintptr(starts[i]),GLsizeiptr(sizes[i]));
            else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,slots[i],GLuint(names[i]));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,GLuint(generic));
    }
};
}
struct MeteorShowerRenderer::Impl final : CustomRenderer
{
    struct Mesh
    {
        GLuint vao=0,vertices=0,indices=0,instances=0;
        GLsizei count=0;
        std::vector<PackedInstance> batch;
    };
    const ptrClass* engine=nullptr;
    std::array<Mesh,BucketCount> meshes;
    std::array<Instance,MaxMeteors> source{};
    std::array<glm::vec3,VariantCount> halfExtents{};
    std::array<unsigned,MaxMeteors> lods{};
    std::array<std::uint64_t,MaxMeteors> lodIds{};
    std::unique_ptr<Ge::Empty> anchor;
    std::unique_ptr<Ge::CameraRelativeModelFrame> relative;
    Ge::GraphiquePipeline* rock=nullptr;
    Ge::GraphiquePipeline* shadow=nullptr;
    std::uint64_t revision=0;
    bool registered=false;
    RenderDiagnostics stats;

    void prepareRenderer() override
    { stats.visibleInstances=stats.opaqueDrawCalls=stats.shadowDrawCalls=0;stats.uploadedInstanceBytes=0;stats.bucketCounts={}; }
    std::uint64_t shadowCasterBoundsRevision() const override { return revision; }
    std::uint64_t shadowContentRevision() const override { return revision; }
    void appendShadowCasterBounds(std::vector<Ge::ShadowCasterBounds>& out) const override
    {
        for(const auto& item:source)if(item.id)
        {
            const auto rotation=glm::mat3_cast(item.rotation);
            const glm::mat3 absolute(glm::abs(rotation[0]),glm::abs(rotation[1]),glm::abs(rotation[2]));
            const glm::dvec3 extent(absolute*(halfExtents[item.variant]*item.diameter));
            out.push_back({item.position-extent,item.position+extent});
        }
    }
    void draw(bool shadows,unsigned layer)
    {
        const auto* camera=engine->cameraManager->getCurrentCamera();
        if(!camera)return;
        const glm::dvec3 origin=relative->cameraOrigin();
        glm::mat4 clip;
        if(shadows)
        {
            if(!engine->lightManager->getRelativeShadowMatrix(layer,origin,clip))return;
        }
        else clip=camera->getProjectionMatrix()*glm::mat4(glm::mat3(camera->getViewMatrix()));
        for(auto& mesh:meshes)mesh.batch.clear();
        for(std::size_t i=0;i<source.size();++i)
        {
            const auto& item=source[i];if(!item.id)continue;
            const auto offset=item.position-origin;
            // Double sphere test prevents overflow before conversion. The
            // camera far plane remains authoritative for visible geometry.
            const double distance=glm::length(offset);
            const float radius=glm::length(halfExtents[item.variant])*item.diameter;
            if(!shadows)
            {
                // Classify off-screen casters too, before shadow-cache selection.
                // Shadow passes reuse this view LOD and never mutate its token.
                const unsigned previous=lodIds[i]==item.id?lods[i]:2;
                const unsigned selected=selectLod(float((std::min)(distance,1.e10))/item.diameter,previous);
                if(lodIds[i]!=item.id||lods[i]!=selected)
                    revision=Ge::nextShadowCasterBoundsRevision();
                lodIds[i]=item.id;lods[i]=selected;
            }
            if(distance>100000.0+radius)continue;
            const glm::vec3 centre(offset);
            if(!inFrustum(clip,centre,radius))continue;
            const unsigned bucket=item.variant*3+lods[i];
            PackedInstance packed;
            packed.model=glm::translate(glm::mat4(1),centre)*glm::mat4_cast(item.rotation)*
                glm::scale(glm::mat4(1),glm::vec3(item.diameter));
            packed.presentation={std::clamp(item.visibility,0.0f,1.0f),std::clamp(item.heat,0.0f,1.0f),0,0};
            meshes[bucket].batch.push_back(packed);
            if(!shadows){++stats.visibleInstances;++stats.bucketCounts[bucket];}
        }
        bool any=false;for(const auto& mesh:meshes)any=any||!mesh.batch.empty();
        if(!any)return;
        RestoreBindings restore;
        const auto* pipeline=shadows?shadow:rock;
        glUseProgram(pipeline->getProgram());
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,7,relative->buffer());
        if(shadows)glUniform1i(shadow->getShadowOffsetLocation(),GLint(layer));
        for(auto& mesh:meshes)if(!mesh.batch.empty())
        {
            const auto bytes=mesh.batch.size()*sizeof(PackedInstance);
            glNamedBufferData(mesh.instances,GLsizeiptr(bytes),mesh.batch.data(),GL_STREAM_DRAW);
            stats.uploadedInstanceBytes+=bytes;
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER,4,mesh.instances);glBindVertexArray(mesh.vao);
            glDrawElementsInstanced(GL_TRIANGLES,mesh.count,GL_UNSIGNED_INT,nullptr,GLsizei(mesh.batch.size()));
            if(shadows)++stats.shadowDrawCalls;else++stats.opaqueDrawCalls;
        }
    }
    void drawRenderer() override { if(registered)draw(false,0); }
    void drawShadowRenderer(unsigned layer) override { if(registered)draw(true,layer); }
};

MeteorShowerRenderer::MeteorShowerRenderer():m(std::make_unique<Impl>()){}
MeteorShowerRenderer::~MeteorShowerRenderer(){release();}
bool MeteorShowerRenderer::initialize(const ptrClass* engine,
    std::array<EnduranceMeteorite::Meteorite,3>&& assets,std::string& error)
{
    release();
    if(!engine||!engine->graphiquePipelineManager||!engine->cameraManager||!engine->lightManager)
    {error="Meteorite renderer requires initialized camera, light and pipeline services.";return false;}
    try
    {
        m->engine=engine;
        m->anchor=std::make_unique<Ge::Empty>();m->anchor->setName("Lunar meteor shower render frame");
        m->relative=std::make_unique<Ge::CameraRelativeModelFrame>();
        if(!m->relative->initialize(engine,m->anchor.get(),m->anchor.get()))
            throw std::runtime_error("Cannot create a precise meteorite render frame.");
        auto* pipelines=engine->graphiquePipelineManager;
        Ge::ShaderCacheOptions cache;cache.enabled=true;
        m->rock=pipelines->createPipeline(resource("../Asset/Shader/Meteorite/rock.fs.glsl"),
            resource("../Asset/Shader/Meteorite/rock.vs.glsl"),false,true,false,1,"",cache);
        if(!m->rock||!m->rock->isValid())throw std::runtime_error(m->rock?m->rock->getLastError():"Cannot create meteorite shader.");
        m->shadow=pipelines->createPipeline(resource("../Asset/Shader/Meteorite/shadow.fs.glsl"),
            resource("../Asset/Shader/Meteorite/shadow.vs.glsl"),false,true,false,1,"#define GE_CAMERA_RELATIVE\n",cache);
        if(!m->shadow||!m->shadow->isValid())throw std::runtime_error(m->shadow?m->shadow->getLastError():"Cannot create meteorite shadow shader.");
        for(unsigned variant=0;variant<VariantCount;++variant)
        {
            auto& asset=assets[variant];
            const auto extent=asset.boundsMax-asset.boundsMin;
            const auto diameter=(std::max)({extent.x,extent.y,extent.z});
            if(!finite(glm::dvec3(asset.boundsMin))||!finite(glm::dvec3(asset.boundsMax))||!Ge::finiteShadowCoordinate(diameter)||diameter<.00001f)
                throw std::runtime_error("Invalid meteorite bounds.");
            const auto centre=(asset.boundsMax+asset.boundsMin)*.5f;
            m->halfExtents[variant]=extent*(.5f/diameter);
            for(unsigned lod=0;lod<3;++lod)
            {
                auto& input=asset.lods[lod];auto& mesh=m->meshes[variant*3+lod];
                if(input.vertices.empty()||input.indices.empty()||input.indices.size()>1000000||input.vertices.size()>170000)
                    throw std::runtime_error("Meteorite asset must provide three bounded mesh LODs.");
                std::vector<PackedVertex> vertices;vertices.reserve(input.vertices.size());
                for(const auto& vertex:input.vertices)
                    vertices.push_back({(vertex.position-centre)/diameter,vertex.normal,glm::vec3(vertex.color)});
                glCreateVertexArrays(1,&mesh.vao);glCreateBuffers(1,&mesh.vertices);
                glCreateBuffers(1,&mesh.indices);glCreateBuffers(1,&mesh.instances);
                if(!mesh.vao||!mesh.vertices||!mesh.indices||!mesh.instances)
                    throw std::runtime_error("Cannot allocate meteorite geometry buffers.");
                glNamedBufferData(mesh.vertices,GLsizeiptr(vertices.size()*sizeof(PackedVertex)),vertices.data(),GL_STATIC_DRAW);
                glNamedBufferData(mesh.indices,GLsizeiptr(input.indices.size()*sizeof(std::uint32_t)),input.indices.data(),GL_STATIC_DRAW);
                glNamedBufferData(mesh.instances,sizeof(PackedInstance),nullptr,GL_STREAM_DRAW);
                glVertexArrayVertexBuffer(mesh.vao,0,mesh.vertices,0,sizeof(PackedVertex));
                glVertexArrayElementBuffer(mesh.vao,mesh.indices);
                for(unsigned attribute=0;attribute<3;++attribute)
                {
                    glEnableVertexArrayAttrib(mesh.vao,attribute);
                    glVertexArrayAttribFormat(mesh.vao,attribute,3,GL_FLOAT,GL_FALSE,attribute*12);
                    glVertexArrayAttribBinding(mesh.vao,attribute,0);
                }
                mesh.count=GLsizei(input.indices.size());mesh.batch.reserve(MaxMeteors);
                m->stats.geometryBytes+=vertices.size()*sizeof(PackedVertex)+input.indices.size()*sizeof(std::uint32_t);
                // The event retains only GPU geometry after each upload.
                input=EnduranceMeteorite::Mesh{};
            }
        }
        m->revision=Ge::nextShadowCasterBoundsRevision();
        pipelines->addCustomRenderer(m.get());m->registered=true;
        error.clear();return true;
    }
    catch(const std::exception& e){error=e.what();release();return false;}
}
void MeteorShowerRenderer::setInstances(const Instance* instances,std::size_t count)
{
    if(!m->registered)return;
    count=instances?(std::min)(count,MaxMeteors):0;
    bool changed=false;
    for(std::size_t i=0;i<MaxMeteors;++i)
    {
        Instance value;
        if(i<count&&valid(instances[i]))
        {value=instances[i];value.rotation=glm::normalize(value.rotation);}
        if(!same(m->source[i],value)){m->source[i]=value;changed=true;}
    }
    if(changed)m->revision=Ge::nextShadowCasterBoundsRevision();
}
void MeteorShowerRenderer::clear(){setInstances(nullptr,0);}
void MeteorShowerRenderer::release()
{
    if(!m)return;
    if(m->engine)
    {
        auto* pipelines=m->engine->graphiquePipelineManager;
        if(m->registered)pipelines->removeCustomRenderer(m.get());
        m->relative.reset();
        for(auto& mesh:m->meshes)
        {
            if(mesh.vao)glDeleteVertexArrays(1,&mesh.vao);
            const GLuint buffers[]{mesh.vertices,mesh.indices,mesh.instances};
            glDeleteBuffers(3,buffers);
        }
        if(m->rock)pipelines->destroyPipeline(m->rock);
        if(m->shadow)pipelines->destroyPipeline(m->shadow);
    }
    m=std::make_unique<Impl>();
}
bool MeteorShowerRenderer::ready() const{return m->registered;}
const std::array<glm::vec3,3>& MeteorShowerRenderer::normalizedHalfExtents() const{return m->halfExtents;}
const Ge::CameraRelativeModelFrame* MeteorShowerRenderer::relativeFrame() const{return m->relative.get();}
const RenderDiagnostics& MeteorShowerRenderer::diagnostics() const{return m->stats;}
}
