// Production particle adapter + ParticleSystem + allocator + shader compiler.
// Engine entry points are fixtures; GPU work and resource ownership are real.
#include "glcore.hpp"
#include "EnduranceFootstepParticles.hpp"
#include "EnduranceFootstepProfiles.hpp"
#include "ParticleSystem.hpp"
#include "Engine.hpp"
#include "RenderingEngine.hpp"
#include "GraphicsDataMisc.hpp"
#include "GraphiquePipeline.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <vector>

namespace {
using namespace EnduranceCharacter;
void require(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
void checkGL(const char* stage) {
    const auto error=glGetError();
    if(error) throw std::runtime_error(std::string(stage)+" GL error "+std::to_string(error));
}

struct Calls {
    unsigned dispatch=0,draw=0,program=0,buffer=0,data=0,subdata=0;
};
struct Init { GLuint buffer=0,offset=0,count=0,settings=0; } lastInit;
Calls calls;
std::set<GLuint> ownedBuffers,ownedPrograms,ownedVaos;
GLuint drawData=0,drawInstances=0;
unsigned largestDrawInstanceCount=0;
bool skipRasterization = false;
PFNGLDISPATCHCOMPUTEPROC dispatchOriginal;
PFNGLDRAWARRAYSINSTANCEDPROC drawOriginal;
PFNGLCREATEPROGRAMPROC createProgramOriginal;
PFNGLDELETEPROGRAMPROC deleteProgramOriginal;
PFNGLGENBUFFERSPROC genBuffersOriginal;
PFNGLDELETEBUFFERSPROC deleteBuffersOriginal;
PFNGLBUFFERDATAPROC bufferDataOriginal;
PFNGLBUFFERSUBDATAPROC bufferSubDataOriginal;
PFNGLGENVERTEXARRAYSPROC genVaosOriginal;
PFNGLDELETEVERTEXARRAYSPROC deleteVaosOriginal;
void GLAPIENTRY dispatchHook(GLuint x,GLuint y,GLuint z) {
    ++calls.dispatch;
    GLint program=0; glGetIntegerv(GL_CURRENT_PROGRAM,&program);
    auto location=glGetUniformLocation(program,"u_offset");
    const auto settingsLocation=glGetUniformLocation(program,"u_offsetSettings");
    if(location>=0 && settingsLocation>=0) {
        GLint buffer=0; glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,0,&buffer);
        lastInit.buffer=GLuint(buffer);
        glGetUniformuiv(program,location,&lastInit.offset);
        glGetUniformuiv(program,glGetUniformLocation(program,"u_count"),&lastInit.count);
        glGetUniformuiv(program,settingsLocation,&lastInit.settings);
    }
    dispatchOriginal(x,y,z);
}
void GLAPIENTRY drawHook(GLenum mode,GLint first,GLsizei count,GLsizei instances) {
    ++calls.draw;
    largestDrawInstanceCount=(std::max)(largestDrawInstanceCount,unsigned(instances));
    GLint buffer=0;
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,6,&buffer); drawData=GLuint(buffer);
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,7,&buffer); drawInstances=GLuint(buffer);
    if (!skipRasterization) drawOriginal(mode,first,count,instances);
}
GLuint GLAPIENTRY createProgramHook() {
    ++calls.program; const auto id=createProgramOriginal(); ownedPrograms.insert(id); return id;
}
void GLAPIENTRY deleteProgramHook(GLuint id) { ownedPrograms.erase(id); deleteProgramOriginal(id); }
void GLAPIENTRY genBuffersHook(GLsizei n,GLuint* ids) {
    calls.buffer+=unsigned(n); genBuffersOriginal(n,ids); for(int i=0;i<n;++i) ownedBuffers.insert(ids[i]);
}
void GLAPIENTRY deleteBuffersHook(GLsizei n,const GLuint* ids) {
    for(int i=0;i<n;++i) ownedBuffers.erase(ids[i]); deleteBuffersOriginal(n,ids);
}
void GLAPIENTRY bufferDataHook(GLenum target,GLsizeiptr size,const void* data,GLenum usage) {
    ++calls.data; bufferDataOriginal(target,size,data,usage);
}
void GLAPIENTRY bufferSubDataHook(GLenum target,GLintptr offset,GLsizeiptr size,const void* data) {
    ++calls.subdata; require(data!=nullptr || size==0,"Allocator uploaded a null data pointer");
    bufferSubDataOriginal(target,offset,size,data);
}
void GLAPIENTRY genVaosHook(GLsizei n, GLuint* ids) {
    genVaosOriginal(n,ids); for (int i=0;i<n;++i) ownedVaos.insert(ids[i]);
}
void GLAPIENTRY deleteVaosHook(GLsizei n, const GLuint* ids) {
    for (int i=0;i<n;++i) ownedVaos.erase(ids[i]); deleteVaosOriginal(n,ids);
}
struct Hooks {
    Hooks() {
#define HOOK(name,lower) lower##Original=__glew##name; __glew##name=lower##Hook
        HOOK(DispatchCompute,dispatch); HOOK(DrawArraysInstanced,draw);
        HOOK(CreateProgram,createProgram); HOOK(DeleteProgram,deleteProgram);
        HOOK(GenBuffers,genBuffers); HOOK(DeleteBuffers,deleteBuffers);
        HOOK(BufferData,bufferData); HOOK(BufferSubData,bufferSubData);
        HOOK(GenVertexArrays,genVaos); HOOK(DeleteVertexArrays,deleteVaos);
#undef HOOK
    }
    ~Hooks() {
#define RESTORE(name,lower) __glew##name=lower##Original
        RESTORE(DispatchCompute,dispatch); RESTORE(DrawArraysInstanced,draw);
        RESTORE(CreateProgram,createProgram); RESTORE(DeleteProgram,deleteProgram);
        RESTORE(GenBuffers,genBuffers); RESTORE(DeleteBuffers,deleteBuffers);
        RESTORE(BufferData,bufferData); RESTORE(BufferSubData,bufferSubData);
        RESTORE(GenVertexArrays,genVaos); RESTORE(DeleteVertexArrays,deleteVaos);
#undef RESTORE
    }
};

std::vector<GLint64> snapshot() {
    std::vector<GLint64> result;
    for(auto name: {GL_CURRENT_PROGRAM,GL_VERTEX_ARRAY_BINDING,GL_ACTIVE_TEXTURE,
                   GL_SHADER_STORAGE_BUFFER_BINDING,GL_UNIFORM_BUFFER_BINDING,
                   GL_COPY_READ_BUFFER_BINDING,GL_COPY_WRITE_BUFFER_BINDING,
                   GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_FRAMEBUFFER_BINDING,
                   GL_BLEND_SRC_RGB,GL_BLEND_DST_RGB,GL_CULL_FACE_MODE}) {
        GLint value=0; glGetIntegerv(name,&value); result.push_back(value);
    }
    for(auto capability: {GL_CULL_FACE,GL_BLEND,GL_DEPTH_TEST}) result.push_back(glIsEnabled(capability));
    for(unsigned slot: {0u,3u,6u,7u,8u}) {
        GLint value=0; GLint64 start=0,size=0;
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,slot,&value);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,slot,&start);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,slot,&size);
        result.insert(result.end(),{value,start,size});
    }
    GLint value=0; GLint64 start=0,size=0;
    glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING,6,&value);
    glGetInteger64i_v(GL_UNIFORM_BUFFER_START,6,&start);
    glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE,6,&size);
    result.insert(result.end(),{value,start,size});
    GLint active=0; glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    for(unsigned unit: {0u,10u,12u,13u}) {
        glActiveTexture(GL_TEXTURE0+unit);
        for(auto target: {GL_TEXTURE_BINDING_2D,GL_TEXTURE_BINDING_3D}) {
            glGetIntegerv(target,&value); result.push_back(value);
        }
        glGetIntegeri_v(GL_SAMPLER_BINDING,unit,&value); result.push_back(value);
    }
    glActiveTexture(active);
    return result;
}

struct Fixture {
    GraphicsDataMisc data{};
    Ge::Time time;
    Ge::Textures white;
    Ge::GraphiquePipelineManager pipelines;
    Ge::RenderingEngine renderer;
    ptrClass pointers;
    std::array<GLuint,5> buffers{};
    std::array<GLuint,4> textures{};
    GLuint sampler=0,vao=0,fbo=0,program=0;
    float seconds=0;
    Fixture() {
        pointers={&pipelines,&renderer,&data,&time};
        Ge::Engine::pointers=&pointers;
        Ge::RenderingEngine::attach(pipelines,&data);
        data.str_width=data.str_height=32;
        glGenBuffers(buffers.size(),buffers.data());
        std::array<float,1024> zeros{};
        for(auto buffer:buffers) {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);
            glBufferData(GL_SHADER_STORAGE_BUFFER,sizeof zeros,zeros.data(),GL_DYNAMIC_DRAW);
        }
        // Camera block begins at a nonzero offset, so base-only restoration fails.
        std::array<float,52> camera{};
        for(unsigned start: {4u,20u,36u}) for(unsigned i=0;i<4;++i) camera[start+i*5]=1;
        camera[36]=camera[41]=1.3f; camera[46]=-1.002f; camera[47]=-1; camera[50]=-.2f;camera[51]=0;
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[0]);
        glBufferSubData(GL_SHADER_STORAGE_BUFFER,1024,sizeof camera,camera.data());
        data.str_work_id=buffers[4];
        glGenTextures(textures.size(),textures.data());
        for(unsigned i=0;i<textures.size();++i) {
            const auto target=i==3?GL_TEXTURE_3D:GL_TEXTURE_2D;
            glBindTexture(target,textures[i]);
            std::vector<float> pixels(32*32*4,1.f);
            if(i==1) for(unsigned n=0;n<pixels.size();n+=4) {pixels[n]=-10000;pixels[n+1]=0;}
            if(i==3) glTexImage3D(target,0,GL_RGBA32F,1,1,1,0,GL_RGBA,GL_FLOAT,pixels.data());
            else glTexImage2D(target,0,GL_RGBA32F,32,32,0,GL_RGBA,GL_FLOAT,pixels.data());
            glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        }
        white.id=textures[0]; data.str_default_texture=&white;
        renderer.framebuffer.position=textures[1];
        renderer.atmosphere.buffer=buffers[4]; renderer.atmosphere.volume=textures[3];
        glGenFramebuffers(1,&fbo);glBindFramebuffer(GL_FRAMEBUFFER,fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[2],0);
        require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Fixture framebuffer");
        glViewport(0,0,32,32);glDisable(GL_DEPTH_TEST);
        glGenVertexArrays(1,&vao);glGenSamplers(1,&sampler);
        glSamplerParameteri(sampler,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glSamplerParameteri(sampler,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        const char* source="#version 450 core\nlayout(local_size_x=1) in;void main(){}";
        auto shader=glCreateShader(GL_COMPUTE_SHADER);glShaderSource(shader,1,&source,nullptr);glCompileShader(shader);
        program=glCreateProgram();glAttachShader(program,shader);glLinkProgram(program);glDeleteShader(shader);
        bindSentinels();checkGL("fixture");
    }
    void bindSentinels() {
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER,0,buffers[0],1024,208);
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER,3,buffers[1],1024,64);
        for(unsigned slot: {6u,7u,8u}) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,slot,buffers[2],1024,128);
        glBindBufferRange(GL_UNIFORM_BUFFER,6,buffers[3],1024,512);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[4]);glBindBuffer(GL_UNIFORM_BUFFER,buffers[4]);
        glBindBuffer(GL_COPY_READ_BUFFER,buffers[0]);glBindBuffer(GL_COPY_WRITE_BUFFER,buffers[1]);
        for(unsigned unit: {0u,10u,12u,13u}) {
            glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,textures[0]);
            glBindTexture(GL_TEXTURE_3D,textures[3]);glBindSampler(unit,sampler);
        }
        glActiveTexture(GL_TEXTURE4);glBindVertexArray(vao);glUseProgram(program);
        glEnable(GL_CULL_FACE);glDepthMask(GL_TRUE);
    }
    void tick() {
        seconds += time.getDeltaTime();
        glNamedBufferSubData(buffers[1],1024+sizeof(float),sizeof(seconds),&seconds);
    }
    ~Fixture() {
        glUseProgram(0);glDeleteProgram(program);glDeleteSamplers(1,&sampler);
        glDeleteVertexArrays(1,&vao);glDeleteFramebuffers(1,&fbo);
        glDeleteTextures(textures.size(),textures.data());glDeleteBuffers(buffers.size(),buffers.data());
        Ge::Engine::pointers=nullptr;
    }
};

struct BurstReadback {
    glm::vec4 anchorAge,normalLife,windOpacity,surfaceSpread,colorLift,radiusStrength;
    glm::uvec4 seedCounts;
    glm::vec4 coneDirectionAngle,launchMotion,windDisplacement;
};
static_assert(sizeof(BurstReadback)==160,"Test reads the published footstep settings ABI");

std::vector<BurstReadback> readBursts() {
    require(drawData && drawInstances,"No actual instanced particle buffers were bound");
    std::array<std::uint32_t,EnduranceFootstepParticles::MaxBursts> offsets{};
    glGetNamedBufferSubData(drawInstances,0,sizeof offsets,offsets.data());
    std::vector<BurstReadback> result;
    for(auto offset:offsets) {
        require(offset>=offsets.size() && offset<offsets.size()*5,"Invalid instanced-group address");
        std::array<std::uint32_t,4> group{};
        glGetNamedBufferSubData(drawInstances,offset*sizeof(float),sizeof group,group.data());
        require(group[1]==40 && group[3]==EnduranceFootstepParticles::ParticlesPerBurst,
            "Footstep group has wrong settings stride or particle capacity");
        BurstReadback burst{};
        glGetNamedBufferSubData(drawData,group[0]*sizeof(float),sizeof burst,&burst);
        result.push_back(burst);
    }
    return result;
}

bool sameResources(const Calls& before) {
    return calls.buffer==before.buffer && calls.data==before.data && calls.program==before.program;
}

void run() {
    static_assert(EnduranceFootstepParticles::QuantityMultiplier==10 &&
        EnduranceFootstepParticles::LifetimeMultiplier==2.f &&
        EnduranceFootstepParticles::SizeMultiplier==2.f,
        "Requested footstep changes must stay exactly 10x quantity, 2x lifetime and 2x size");
    static_assert(EnduranceFootstepParticles::MaxBursts==32 &&
        EnduranceFootstepParticles::MaxBillows==80 && EnduranceFootstepParticles::MaxGrains==40 &&
        EnduranceFootstepParticles::ParticlesPerBurst==120 && EnduranceFootstepParticles::MaxParticles==3840,
        "Review lifecycle coverage when the fixed footstep pool capacity changes");
    Fixture f;
    Hooks hooks;
    EnduranceFootstepParticles adapter;
    require(!adapter.initialize(nullptr),"Null rendering services accepted");
    const auto beforeInit=snapshot();
    require(adapter.initialize(&f.pointers),adapter.error().c_str());
    require(snapshot()==beforeInit,"Initialization leaked GL state or buffer ranges");
    require(f.renderer.callbacks.size()==1 && adapter.diagnostics().liveBursts==0 &&
        adapter.diagnostics().liveParticles==0,"Initialized pool must retain one dormant callback");
    const auto callbackOwner=f.renderer.callbacks.begin()->first;
    const auto* callbackNode=&*f.renderer.callbacks.begin();
    const auto stableCallback=[&]() {
        return f.renderer.callbacks.size()==1 && f.renderer.callbacks.begin()->first==callbackOwner &&
            &*f.renderer.callbacks.begin()==callbackNode;
    };
    require(f.pipelines.GetPipelines().size()==2,"Unexpected footstep/base graphics pipeline count");
    const auto allocated=calls;
    const auto allocatedBuffers=ownedBuffers,allocatedPrograms=ownedPrograms,allocatedVaos=ownedVaos;
    require(allocatedBuffers.size()==2 && allocatedVaos.size()==1,
        "Footstep pool did not reuse the two shared allocators and one VAO");

    const auto update=[&](float dt) {
        const auto before=snapshot();
        adapter.update(dt);
        require(stableCallback(),"Update replaced the permanent callback");
        require(snapshot()==before,"Footstep update leaked indexed buffers, program or VAO");
        checkGL("footstep update");
    };
    const auto updateWind=[&](float dt, const glm::vec3& wind) {
        const auto before=snapshot();
        adapter.update(dt,wind);
        require(stableCallback(),"Live wind replaced the permanent callback");
        require(snapshot()==before,"Live wind update leaked GL state");
        checkGL("footstep live wind update");
    };
    const auto emit=[&](const FootstepBurst& burst) {
        const auto before=snapshot();
        const bool result=adapter.emit(burst);
        require(stableCallback(),"Emission replaced the permanent callback");
        require(snapshot()==before,"Footstep emission leaked GL state");
        checkGL("footstep emission");
        return result;
    };
    const auto clear=[&]() {
        const auto before=snapshot();
        adapter.clear();
        require(stableCallback(),"Clear replaced the permanent callback");
        require(snapshot()==before,"Footstep clear leaked GL state");
        checkGL("footstep clear");
    };
    const auto render=[&]() {
        const auto before=snapshot();
        bool depthWrite=true; glDepthMask(GL_TRUE);
        f.renderer.render(&depthWrite);
        require(stableCallback(),"Rendering replaced the permanent callback");
        require(snapshot()==before,"Footstep rendering leaked textures/samplers, buffer ranges, program or VAO");
        GLboolean actualDepth=GL_TRUE; glGetBooleanv(GL_DEPTH_WRITEMASK,&actualDepth);
        if(adapter.diagnostics().liveBursts)
            require(!depthWrite && actualDepth==GL_FALSE,"Particle shared depth-write protocol was not respected");
        else require(depthWrite && actualDepth==GL_TRUE,"Dormant renderer changed depth-write state");
        checkGL("footstep rendering");
    };

    for(unsigned i=0;i<12;++i) { update(1.f/60.f);render(); }
    require(sameResources(allocated) && calls.dispatch==allocated.dispatch && calls.draw==allocated.draw &&
        calls.subdata==allocated.subdata && f.renderer.calls==12 && stableCallback(),
        "The permanent dormant callback submitted GPU work or changed registration");
    std::cout<<"PASS dormant fixed pool: one stable callback, no uploads, dispatches or draws\n";

    FootstepBurst burst;
    burst.point={0,-.05f,-3}; burst.color={.32f,.23f,.11f};
    burst.initialRadius=.07f;burst.finalRadius=.32f;burst.lifeSeconds=.8f;burst.seed=101;
    std::vector<FootstepBurst> invalid;
    const float nan=std::numeric_limits<float>::quiet_NaN();
    for(unsigned field=0;field<17;++field) {
        auto value=burst;
        switch(field) {
        case 0:value.point.x=nan;break;case 1:value.normal.y=nan;break;
        case 2:value.wind.z=nan;break;case 3:value.surfaceVelocity.x=nan;break;
        case 4:value.color.y=nan;break;case 5:value.opacity=nan;break;
        case 6:value.lifeSeconds=nan;break;case 7:value.initialRadius=nan;break;
        case 8:value.finalRadius=nan;break;case 9:value.lift=nan;break;
        case 10:value.spread=nan;break;case 11:value.speedStrength=nan;break;
        case 12:value.density=nan;break;case 13:value.travelVelocity.x=nan;break;
        case 14:value.spatialScale=nan;break;case 15:value.timeScale=nan;break;
        default:value.normal={0,0,0};break;
        }
        invalid.push_back(value);
    }
    auto noDensity=burst;noDensity.density=0;invalid.push_back(noDensity);
    auto noOpacity=burst;noOpacity.opacity=0;invalid.push_back(noOpacity);
    auto badLife=burst;badLife.lifeSeconds=-1;invalid.push_back(badLife);
    auto badRadius=burst;badRadius.initialRadius=-1;invalid.push_back(badRadius);
    const auto beforeInvalid=calls;
    for(const auto& value:invalid) require(!emit(value),"Invalid footstep burst was accepted");
    require(adapter.diagnostics().dropped==invalid.size() && adapter.diagnostics().liveBursts==0 &&
        stableCallback() && calls.subdata==beforeInvalid.subdata &&
        calls.dispatch==beforeInvalid.dispatch && sameResources(beforeInvalid),
        "Rejected footstep bursts changed GPU work, allocation or live state");

    require(emit(burst),"Valid first footstep was rejected");
    require(adapter.diagnostics().liveBursts==1 && adapter.diagnostics().liveParticles==120 &&
        stableCallback(),"First burst changed the permanent adapter callback");
    update(.15f);
    glClearColor(0,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
    const auto beforeDraw=calls;
    render();
    require(calls.draw==beforeDraw.draw+1 && calls.dispatch==beforeDraw.dispatch+1,
        "A live pool did not use one batch and one compatibility dispatch");
    std::vector<float> pixels(32*32*4);
    glReadPixels(0,0,32,32,GL_RGBA,GL_FLOAT,pixels.data());
    bool visible=false;
    for(float value:pixels) {
        require(std::isfinite(value),"An ordinary burst rendered non-finite pixels");
        visible|=value>1.e-5f;
    }
    require(visible,"The finite, visible fixture footstep rendered no coverage");
    const auto firstReadback=readBursts();
    require(std::count_if(firstReadback.begin(),firstReadback.end(),[](const auto& s){return s.anchorAge.w>=0;})==1,
        "Inactive GPU settings were not hidden in the fixed pool");
    for(const auto& data:firstReadback) if(data.anchorAge.w>=0) {
        require(glm::vec3(data.anchorAge)==burst.point && std::abs(data.anchorAge.w-.15f)<1e-6f &&
            data.seedCounts.x==101 && data.seedCounts.y==80 && data.seedCounts.z==40 && data.seedCounts.w==80 &&
            std::abs(data.normalLife.w-1.6f)<1e-6f &&
            std::abs(data.radiusStrength.x-.14f)<1e-6f && std::abs(data.radiusStrength.y-.64f)<1e-6f &&
            data.radiusStrength.w==2.f,
            "GPU burst lost its birth anchor or exact 10x count / 2x lifetime / 2x size multipliers");
    }
    const auto invalidTime=calls;
    for(float dt:{nan,std::numeric_limits<float>::infinity(),-1.f,0.f}) update(dt);
    require(calls.subdata==invalidTime.subdata && adapter.diagnostics().liveBursts==1,
        "Invalid or zero delta time advanced or uploaded the pool");

    for(unsigned i=1;i<EnduranceFootstepParticles::MaxBursts;++i) {
        auto next=burst;next.seed=101+i;next.point.x=float(i)*.04f;
        require(emit(next),"The fixed pool refused a legal slot");
    }
    require(adapter.diagnostics().liveBursts==32 && adapter.diagnostics().liveParticles==3840,
        "The thirty-two-burst pool did not reach its exact 3840-particle limit");
    const auto beforeOverflow=calls;const auto drops=adapter.diagnostics().dropped;
    require(!emit(burst) && adapter.diagnostics().dropped==drops+1 &&
        adapter.diagnostics().liveParticles==3840 && calls.subdata==beforeOverflow.subdata,
        "The thirty-third burst overwrote live particles or uploaded beyond capacity");
    largestDrawInstanceCount=0;const auto fullDraw=calls;
    render();
    require(calls.draw==fullDraw.draw+1 && calls.dispatch==fullDraw.dispatch+1 &&
        largestDrawInstanceCount==32 && sameResources(allocated),
        "Multiple footfalls rebuilt resources or failed to share one instanced batch");
    const auto fullReadback=readBursts();
    for(const auto& data:fullReadback) {
        require(data.anchorAge.w>=0 && data.seedCounts.y+data.seedCounts.z<=120,
            "A full GPU pool contained an invalid or oversized live burst");
        std::array<float,24> values{};
        std::memcpy(values.data(),&data,sizeof values);
        for(float value:values) require(std::isfinite(value),"GPU footstep settings became non-finite");
    }
    update(.60f);
    require(adapter.diagnostics().liveBursts==32 && adapter.diagnostics().liveParticles==2560,
        "Short-lived grains did not expire independently before the billows");
    const auto agedReadback=readBursts();
    for(unsigned i=0;i<fullReadback.size();++i)
        require(glm::vec3(agedReadback[i].anchorAge)==glm::vec3(fullReadback[i].anchorAge) &&
            agedReadback[i].seedCounts==fullReadback[i].seedCounts,
            "Age updates moved an immutable footfall anchor or changed its seed/counts");
    update(1.1f);
    require(adapter.diagnostics().liveBursts==0 && adapter.diagnostics().liveParticles==0 &&
        stableCallback(),"Expiration retained particles or changed the permanent callback");
    const auto expired=calls;
    for(unsigned i=0;i<4;++i) { update(.1f);render(); }
    require(calls.dispatch==expired.dispatch && calls.draw==expired.draw && calls.subdata==expired.subdata,
        "An expired pool continued uploading or rendering dormant groups");

    auto sparse=burst;sparse.density=.25f;sparse.grains=4;
    require(emit(sparse) && adapter.diagnostics().liveParticles==30 && adapter.diagnostics().reused==1,
        "Expired slot reuse or sparse twenty-billow/ten-grain density failed");
    require(sameResources(allocated) && ownedBuffers==allocatedBuffers &&
        ownedPrograms==allocatedPrograms && ownedVaos==allocatedVaos,
        "Slot reuse reallocated a GPU resource or recompiled shaders");
    const auto emitted=adapter.diagnostics().emitted;
    const auto reused=adapter.diagnostics().reused;
    const auto dropped=adapter.diagnostics().dropped;
    clear();
    require(adapter.diagnostics().liveBursts==0 && adapter.diagnostics().liveParticles==0 &&
        adapter.diagnostics().emitted==emitted && adapter.diagnostics().reused==reused &&
        adapter.diagnostics().dropped==dropped && stableCallback(),
        "Clear retained particles or destroyed cumulative diagnostics");
    for(const auto& settings:readBursts()) require(settings.anchorAge.w<0,
        "Clear left a live GPU slot to reappear on a later burst");
    const auto cleared=calls;clear();render();
    require(calls.subdata==cleared.subdata && calls.draw==cleared.draw && calls.dispatch==cleared.dispatch,
        "Clearing an already dormant pool did GPU work");
    require(emit(burst),"A cleared pool could not emit again");
    std::cout<<"PASS live pool: finite pixels/settings, fixed 32/3840 limit, one batch, anchored ages, grain expiry and allocation-free reuse\n";

    // Verify the central scaling on the real settings uploaded for every
    // catalog recipe. Rounded legacy counts are multiplied, not density before
    // rounding: tiny wetland effects must receive the same exact 10x increase.
    for(std::uint32_t id=0;id<ProceduralTerrain::BiomeCount;++id) {
        clear();
        const auto profile=profileForBiome(id);
        auto recipe=burst;
        recipe.color=profile.color;recipe.opacity=profile.opacity;recipe.lifeSeconds=profile.lifeSeconds;
        recipe.initialRadius=profile.initialRadius;recipe.finalRadius=profile.finalRadius;
        recipe.lift=profile.lift;recipe.spread=profile.spread;recipe.grains=profile.grains;
        recipe.density=profile.density;recipe.seed=1000+id;
        if(id==ProceduralTerrain::MarineBiome) {
            const auto inactive=calls;
            require(!emit(recipe) && adapter.diagnostics().liveBursts==0 &&
                calls.subdata==inactive.subdata,"Marine recipe began emitting after scaling");
            continue;
        }
        require(emit(recipe),"A land biome failed to emit its scaled recipe");
        render();
        const auto all=readBursts();
        const auto found=std::find_if(all.begin(),all.end(),[&](const auto& value) {
            return value.anchorAge.w>=0 && value.seedCounts.x==recipe.seed;
        });
        require(found!=all.end(),"A scaled biome recipe did not reach GPU settings");
        const auto& data=*found;
        const auto billows=unsigned(std::lround(8.f*profile.density))*10;
        const auto grains=unsigned(std::lround(float(profile.grains)*profile.density))*10;
        require(data.seedCounts.y==billows && data.seedCounts.z==grains && data.seedCounts.w==80 &&
            adapter.diagnostics().liveParticles==billows+grains,
            "A biome count was not exactly ten times its original rounded counts");
        require(std::abs(data.normalLife.w-profile.lifeSeconds*2.f)<1e-6f &&
            std::abs(data.radiusStrength.x-profile.initialRadius*2.f)<1e-6f &&
            std::abs(data.radiusStrength.y-profile.finalRadius*2.f)<1e-6f && data.radiusStrength.w==2.f,
            "A biome lifetime, billow radius or grain radius multiplier was clipped or not doubled");
        require(glm::vec3(data.colorLift)==profile.color && data.windOpacity.w==profile.opacity &&
            data.colorLift.w==profile.lift && data.surfaceSpread.w==profile.spread,
            "Scaling changed a biome's tint, opacity, lift or spread");
        if(id==21) {
            require(std::abs(data.normalLife.w-2.3f)<1e-6f,"Red-desert lifetime clipped at the old 2-second cap");
            update(2.01f);
            require(adapter.diagnostics().liveBursts==1 && adapter.diagnostics().liveParticles==80,
                "Red-desert billows expired before their doubled 2.3-second lifetime");
            update(.31f);
            require(adapter.diagnostics().liveBursts==0,"Red-desert billows outlived their finite doubled lifetime");
        }
    }
    require(sameResources(allocated),"Scaled biome recipes reallocated the fixed pool");
    std::cout<<"PASS all 26 biome recipes: exact rounded quantity x10, lifetime/radii x2, unchanged material, marine suppression, red sand lasts 2.3s\n";

    const auto liveSettings=[&]() {
        const auto all=readBursts();
        const auto found=std::find_if(all.begin(),all.end(),[](const auto& value){return value.anchorAge.w>=0;});
        require(found!=all.end(),"No live settings available for motion checks");
        return *found;
    };
    // Existing clouds must follow changing environmental air. A frozen birth
    // vector or a change of anchor would miss the two reversals below.
    clear();
    auto moving=burst;moving.travelVelocity={0,0,40};
    require(emit(moving),"Running cone was rejected");render();
    const auto launched=liveSettings();
    require(std::abs(glm::length(glm::vec3(launched.coneDirectionAngle))-1.f)<1e-6f &&
        launched.coneDirectionAngle.y>.5f && launched.coneDirectionAngle.z<-.2f &&
        launched.launchMotion.x>0 && launched.launchMotion.y>launched.launchMotion.x &&
        launched.launchMotion.z>0 && launched.launchMotion.w>0,
        "A running footfall did not configure a normalized backward/upward cone with speed variance and drag");
    updateWind(.2f,{10,0,0});render();
    const auto rightWind=liveSettings();
    require(rightWind.windDisplacement.x>.03f && std::abs(rightWind.windDisplacement.y)<1e-6f &&
        glm::vec3(rightWind.anchorAge)==moving.point && rightWind.coneDirectionAngle==launched.coneDirectionAngle,
        "Changing wind did not advect the existing cloud independently of its birth anchor and cone");
    updateWind(.4f,{-10,0,0});render();
    const auto leftWind=liveSettings();
    require(leftWind.windDisplacement.x<rightWind.windDisplacement.x &&
        glm::vec3(leftWind.anchorAge)==moving.point,
        "Live wind reversal could not bend an already-emitted cloud");
    const auto beforeInvalidWind=calls;
    updateWind(0,{nan,0,0});
    require(calls.subdata==beforeInvalidWind.subdata,"Invalid wind with zero time uploaded live settings");

    clear();moving.sliding=true;
    require(emit(moving),"Braking cone was rejected");render();
    const auto slide=liveSettings();
    require(slide.coneDirectionAngle.y>.5f && slide.coneDirectionAngle.z>.2f &&
        slide.coneDirectionAngle.w>launched.coneDirectionAngle.w &&
        slide.launchMotion.x>launched.launchMotion.x && slide.launchMotion.y>launched.launchMotion.y,
        "A dragging sole failed to plough a wider, stronger forward cone than a footstep");
    require(slide.seedCounts.y+slide.seedCounts.z<=EnduranceFootstepParticles::ParticlesPerBurst,
        "A stronger braking launch bypassed the fixed particle count budget");

    // The CPU integrates air once per burst analytically; presentation rate
    // must not alter a cloud's drift for an identical piecewise-constant gust.
    std::array<glm::vec3,3> drift{};
    unsigned rateIndex=0;
    for(int rate:{30,60,120}) {
        clear();require(emit(moving),"Wind cadence fixture emission failed");
        for(int frame=0;frame<rate;++frame)
            updateWind(1.f/rate, frame<rate/2 ? glm::vec3(10,0,2) : glm::vec3(-5,0,-1));
        render();drift[rateIndex++]=glm::vec3(liveSettings().windDisplacement);
    }
    require(glm::length(drift[0]-drift[1])<1e-5f && glm::length(drift[0]-drift[2])<1e-5f,
        "Wind integration changed with presentation rate");
    require(sameResources(allocated) && ownedBuffers==allocatedBuffers && ownedPrograms==allocatedPrograms &&
        ownedVaos==allocatedVaos,"Cone/air/braking motion reallocated GPU resources or shaders");
    std::cout<<"PASS cone and live air: backward running/stronger forward braking, world anchors preserved, gust reversal, rate-independent drift and no extra allocation\n";

    // Giant contact recipes reuse the same fixed pool and analytic motion;
    // only distances and time change. Read actual uploaded GPU settings.
    clear();
    auto giant=moving; giant.spatialScale=40; giant.timeScale=2.5f;
    require(emit(giant),"Giant contact recipe rejected"); render();
    const auto giantSettings=liveSettings();
    require(giantSettings.seedCounts==slide.seedCounts &&
        std::abs(giantSettings.normalLife.w-slide.normalLife.w*2.5f)<1e-5f &&
        std::abs(giantSettings.radiusStrength.x-slide.radiusStrength.x*40.f)<1e-5f &&
        std::abs(giantSettings.radiusStrength.y-slide.radiusStrength.y*40.f)<1e-5f &&
        std::abs(giantSettings.launchMotion.x-slide.launchMotion.x*16.f)<1e-5f &&
        std::abs(giantSettings.launchMotion.z-slide.launchMotion.z/2.5f)<1e-5f &&
        giantSettings.windDisplacement.w==2.5f,
        "Giant recipe failed spatial/time scaling or changed particle counts");
    update(giantSettings.normalLife.w+.1f);render();
    require(adapter.diagnostics().liveBursts==0 && sameResources(allocated),
        "Scaled contact failed finite lifetime or allocated new GPU resources");
    std::cout<<"PASS giant contact: scaled cloud/cone/time, identical counts, no extra allocations\n";

    const auto resources=ownedBuffers,programs=ownedPrograms,vaos=ownedVaos;
    f.bindSentinels();const auto releaseState=snapshot();
    adapter.release();adapter.release();
    require(snapshot()==releaseState,"Release changed unrelated engine GL bindings");
    require(ownedBuffers.empty() && ownedPrograms.empty() && ownedVaos.empty() &&
        f.pipelines.GetPipelines().empty() && f.renderer.callbacks.empty(),
        "Release leaked buffers, programs, VAOs, pipelines or transparency callbacks");
    for(auto id:resources) require(!glIsBuffer(id),"Released particle buffer remains alive");
    for(auto id:vaos) require(!glIsVertexArray(id),"Released particle VAO remains alive");
    for(auto id:programs) if(glIsProgram(id)) {
        GLint current=0,deleted=0;glGetIntegerv(GL_CURRENT_PROGRAM,&current);glGetProgramiv(id,GL_DELETE_STATUS,&deleted);
        require(deleted && GLuint(current)!=id,"Released shader program was not deleted or remains bound");
    }
    require(adapter.diagnostics().liveBursts==0 && adapter.diagnostics().liveParticles==0 &&
        adapter.diagnostics().emitted==0 && adapter.diagnostics().dropped==0 && adapter.diagnostics().reused==0,
        "Release did not reset the public particle lifecycle");
    require(adapter.initialize(&f.pointers),"Reinitializing the released pool failed");
    require(f.renderer.callbacks.size()==1,"Reinitialize did not register exactly one dormant callback");
    require(adapter.emit(burst),"Reinitialized pool could not emit");
    adapter.clear();adapter.release();checkGL("footstep release/reinitialize");
    require(ownedBuffers.empty() && ownedPrograms.empty() && ownedVaos.empty() && f.renderer.callbacks.empty(),
        "The second lifecycle leaked resources");
    std::cout<<"PASS GL isolation: indexed ranges, textures/samplers, program/VAO/cull, explicit depth-write protocol, clear/release/reinitialize cleanup\n";
}
}

extern "C" __attribute__((visibility("default"))) int footsteps_validate(const char* root) {
    const auto previous=std::filesystem::current_path();
    try {
        glewExperimental=GL_TRUE;const auto status=glewInit();
        require(status==GLEW_OK || status==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW initialization");
        while(glGetError()!=GL_NO_ERROR) {}
        std::filesystem::current_path(std::filesystem::path(root)/"ENDURANCE");
        run();std::filesystem::current_path(previous);return 1;
    } catch(const std::exception& error) {
        std::filesystem::current_path(previous);std::cerr<<"Native footstep test: "<<error.what()<<'\n';return 0;
    }
}
