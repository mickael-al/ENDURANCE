#include "render_fixture.hpp"
#include "MeteorShowerRenderer.hpp"
#include "MeteoriteBakedAsset.hpp"
#include "CameraRelativeModelFrame.hpp"
#include <iostream>
#include <limits>
#include <cstring>
namespace
{
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
void glCheck(){auto error=glGetError();if(error)throw std::runtime_error("GL error "+std::to_string(error));}
struct Framebuffer
{
    GLuint id=0,depth=0;GLuint color[4]{};static constexpr unsigned Size=256;
    Framebuffer()
    {
        glCreateFramebuffers(1,&id);glCreateTextures(GL_TEXTURE_2D,4,color);
        for(unsigned i=0;i<4;++i)
        {glTextureStorage2D(color[i],1,GL_RGBA32F,Size,Size);glNamedFramebufferTexture(id,GL_COLOR_ATTACHMENT0+i,color[i],0);}
        glCreateTextures(GL_TEXTURE_2D,1,&depth);glTextureStorage2D(depth,1,GL_DEPTH_COMPONENT32F,Size,Size);
        glNamedFramebufferTexture(id,GL_DEPTH_ATTACHMENT,depth,0);
        GLenum targets[]{GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1,GL_COLOR_ATTACHMENT2,GL_COLOR_ATTACHMENT3};
        glNamedFramebufferDrawBuffers(id,4,targets);
        check(glCheckNamedFramebufferStatus(id,GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Framebuffer incomplete");
    }
    ~Framebuffer(){glDeleteTextures(4,color);glDeleteTextures(1,&depth);glDeleteFramebuffers(1,&id);}
    void bind(){glBindFramebuffer(GL_FRAMEBUFFER,id);glViewport(0,0,Size,Size);glClearColor(0,0,0,0);glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);}
    std::vector<float> pixels(unsigned attachment)
    {std::vector<float> values(Size*Size*4);glGetTextureImage(color[attachment],0,GL_RGBA,GL_FLOAT,GLsizei(values.size()*4),values.data());return values;}
};
std::array<EnduranceMeteorite::Meteorite,3> assets()
{
    std::array<EnduranceMeteorite::Meteorite,3> result;std::string error;
    for(unsigned i=0;i<3;++i)check(EnduranceMeteorite::loadBakedMeteorite("ENDURANCE/Ressources/Model/Meteorite/Baked/lunar_meteorite_"+std::to_string(i+1)+".glb",result[i],error),error.c_str());
    return result;
}
void run()
{
    Ge::GraphiquePipelineManager pipelines;Ge::CameraManager cameras;Ge::LightManager lights;
    ptrClass engine{&pipelines,&cameras,&lights};Ge::Empty player;Ge::Camera camera;
    camera.parent=&player;cameras.current=&camera;lights.clip=camera.projection;
    Ge::CameraRelativeModelFrame playerFrame;check(playerFrame.initialize(&engine,&player,&player),"Precise player frame failed");
    EnduranceMeteor::MeteorShowerRenderer renderer;std::string error;
    check(!renderer.ready()&&pipelines.programs==0,"Constructor started inactive GPU work");
    check(renderer.initialize(&engine,assets(),error),error.c_str());
    check(pipelines.renderers.size()==3&&pipelines.programs==2&&pipelines.cachedPrograms==2,"Wrong callback/program count");
    for(const auto& half:renderer.normalizedHalfExtents())check((std::max)({half.x,half.y,half.z})<=.50001f&&(std::max)({half.x,half.y,half.z})>.4999f,"Bounds not normalized");
    Framebuffer target;
    GLuint cameraBuffer=0,sentinel=0;glCreateBuffers(1,&cameraBuffer);glCreateBuffers(1,&sentinel);
    GLint alignment=0;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&alignment);
    glNamedBufferData(sentinel,alignment*4+128,nullptr,GL_STATIC_DRAW);
    auto verifyBindings=[&]
    {
        const GLuint slots[]{4,7};const GLint64 offsets[]{alignment,alignment*2},sizes[]{64,96};
        for(unsigned i=0;i<2;++i)
        {
            GLint name=0;GLint64 start=0,size=0;
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,slots[i],&name);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,slots[i],&start);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,slots[i],&size);
            check(GLuint(name)==sentinel&&start==offsets[i]&&size==sizes[i],"Pass lost an indexed SSBO binding range");
        }
    };
    struct CameraData{glm::vec4 position;glm::mat4 view,invView,projection;};
    std::array<EnduranceMeteor::Instance,EnduranceMeteor::MaxMeteors> poses{};
    auto frame=[&](glm::dvec3 origin,bool shadows)
    {
        player.localPosition=glm::vec3(origin);playerFrame.setAnchorPosition(origin);
        CameraData data{glm::vec4(origin,0),camera.getViewMatrix(),camera.world(),camera.projection};
        glNamedBufferData(cameraBuffer,sizeof data,&data,GL_STREAM_DRAW);glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,cameraBuffer);
        target.bind();glEnable(GL_DEPTH_TEST);glEnable(GL_CULL_FACE);glDisable(GL_BLEND);glDepthMask(GL_TRUE);
        for(auto* callback:pipelines.renderers)callback->prepareRenderer();
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER,4,sentinel,alignment,64);glBindBufferRange(GL_SHADER_STORAGE_BUFFER,7,sentinel,alignment*2,96);
        for(auto* callback:pipelines.renderers)callback->drawRenderer();
        verifyBindings();
        if(shadows)
        {
            glDrawBuffer(GL_NONE);
            for(auto* callback:pipelines.renderers)callback->drawShadowRenderer(0);
            GLenum targets[]{GL_COLOR_ATTACHMENT0,GL_COLOR_ATTACHMENT1,GL_COLOR_ATTACHMENT2,GL_COLOR_ATTACHMENT3};
            glDrawBuffers(4,targets);
            verifyBindings();
        }
        glCheck();
    };
    frame({},false);check(renderer.diagnostics().opaqueDrawCalls==0,"Empty event drew geometry");
    std::vector<float> reference;
    for(auto origin:{glm::dvec3(0),glm::dvec3(1.e9+.125,-1.e9+.375,1.e9+.625)})
    {
        for(unsigned variant=0;variant<3;++variant)for(unsigned lod=0;lod<3;++lod)
        {
            auto& p=poses[variant*3+lod];p.id=1+variant*3+lod;p.variant=variant;p.diameter=100;
            const float distance[]{400,1000,3000};p.position=origin+glm::dvec3((int(variant)-1)*160,0,-distance[lod]);
            p.rotation=glm::angleAxis(glm::radians(float(variant*37+lod*21)),glm::normalize(glm::vec3(1,2,3)));
            p.visibility=1;p.heat=0;
        }
        renderer.setInstances(poses.data(),poses.size());frame(origin,true);
        const auto stats=renderer.diagnostics();check(stats.visibleInstances==9&&stats.opaqueDrawCalls==9,"Three variants/LODs not batched into nine draws");
        check(stats.shadowDrawCalls==9,"Shadow instancing batches missing");
        for(unsigned count:stats.bucketCounts)check(count==1,"Wrong bucket distribution");
        auto pixels=target.pixels(2);unsigned painted=0;
        for(std::size_t i=3;i<pixels.size();i+=4)if(pixels[i]==2)++painted;
        check(painted>100,"Native G-buffer rock render empty or missing relative tag");
        if(reference.empty())reference=pixels;else
        {
            check(reference.size()==pixels.size(),"Capture size changed");float difference=0;
            for(std::size_t i=0;i<pixels.size();++i)difference=(std::max)(difference,std::abs(reference[i]-pixels[i]));
            check(difference<.0001f,"World translation introduced rendering jitter");
        }
        std::vector<Ge::ShadowCasterBounds> bounds;pipelines.renderers.back()->appendShadowCasterBounds(bounds);
        check(bounds.size()==9,"Shadow bounds omitted instances");
        for(auto& bounds:bounds)check(Ge::validShadowCasterBounds(bounds),"Invalid shadow bounds");
    }
    // The full fragment pool still uses one instance batch when mesh/LOD agree.
    const auto origin=glm::dvec3(1.e9+.125,-1.e9+.375,1.e9+.625);
    for(unsigned i=0;i<poses.size();++i)
    {poses[i]=poses[0];poses[i].id=100+i;poses[i].variant=0;poses[i].position=origin+glm::dvec3((int(i%8)-4)*10,(int(i/8)-4)*10,-400);}
    renderer.setInstances(poses.data(),poses.size());frame(origin,false);
    check(renderer.diagnostics().visibleInstances==EnduranceMeteor::MaxMeteors&&renderer.diagnostics().opaqueDrawCalls==1,"Repeated mesh was not instanced");
    // Hide one instance, put one behind camera and reject invalid values.
    poses[0].visibility=0;poses[1].position.z=origin.z+400;poses[2].diameter=std::numeric_limits<float>::quiet_NaN();
    renderer.setInstances(poses.data(),poses.size());frame(origin,false);
    check(renderer.diagnostics().visibleInstances==EnduranceMeteor::MaxMeteors-3,"Visibility/frustum/invalid input filtering failed");
    const auto token=pipelines.renderers.back()->shadowContentRevision();renderer.setInstances(poses.data(),poses.size());
    check(pipelines.renderers.back()->shadowContentRevision()==token,"Identical static poses invalidate shadow cache");
    renderer.clear();frame(origin,false);check(renderer.diagnostics().opaqueDrawCalls==0,"Cleared event still draws");
    renderer.release();check(pipelines.renderers.size()==1&&pipelines.programs==0,"Event release leaked programs/callbacks");
    playerFrame.release();check(pipelines.renderers.empty()&&pipelines.lighting==0,"Precise frame registration leaked");
    glDeleteBuffers(1,&cameraBuffer);glDeleteBuffers(1,&sentinel);glCheck();
}
}
extern "C" int meteor_renderer_tests()
{
    glewExperimental=GL_TRUE;glewInit();while(glGetError()!=GL_NO_ERROR){}
    try{run();std::cout<<"PASS native instanced meteor renderer, nine buckets, full instance pool, far precision, culling, shadows, cleanup\n";return 0;}
    catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
