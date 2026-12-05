// The trail, its GL allocation, shader compiler and rasterization stay real.
// Scene services use the existing particle fixture. Readbacks are test-only.
#include "glcore.hpp"
#include "MeteorShowerEffects.hpp"
#include "EnduranceCameraEffects.hpp"
#include "Engine.hpp"
#include "RenderingEngine.hpp"
#include "GraphicsDataMisc.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok,const char* message) { if(!ok) throw std::runtime_error(message); }
void checkGL(const char* stage) {
    const auto error=glGetError();
    if(error) throw std::runtime_error(std::string(stage)+" GL error "+std::to_string(error));
}
// GL_DEPTH_WRITEMASK deliberately belongs to the transparency-pass protocol:
// the callback changes its shared bool and mask together, rather than restoring it.
std::vector<GLint64> state() {
    std::vector<GLint64> values;
    for(auto name: {GL_CURRENT_PROGRAM,GL_VERTEX_ARRAY_BINDING,GL_ACTIVE_TEXTURE,
                   GL_SHADER_STORAGE_BUFFER_BINDING,GL_UNIFORM_BUFFER_BINDING,
                   GL_DRAW_FRAMEBUFFER_BINDING,GL_READ_FRAMEBUFFER_BINDING,
                   GL_BLEND_SRC_RGB,GL_BLEND_DST_RGB,GL_BLEND_SRC_ALPHA,GL_BLEND_DST_ALPHA,
                   GL_BLEND_EQUATION_RGB,GL_BLEND_EQUATION_ALPHA}) {
        GLint value=0;glGetIntegerv(name,&value);values.push_back(value);
    }
    for(auto capability: {GL_CULL_FACE,GL_BLEND,GL_DEPTH_TEST}) values.push_back(glIsEnabled(capability));
    for(auto target: {GL_SHADER_STORAGE_BUFFER,GL_UNIFORM_BUFFER}) {
        const bool ssbo=target==GL_SHADER_STORAGE_BUFFER;
        for(unsigned index: {0u,6u}) {
            GLint value=0;GLint64 offset=0,size=0;
            glGetIntegeri_v(ssbo?GL_SHADER_STORAGE_BUFFER_BINDING:GL_UNIFORM_BUFFER_BINDING,index,&value);
            glGetInteger64i_v(ssbo?GL_SHADER_STORAGE_BUFFER_START:GL_UNIFORM_BUFFER_START,index,&offset);
            glGetInteger64i_v(ssbo?GL_SHADER_STORAGE_BUFFER_SIZE:GL_UNIFORM_BUFFER_SIZE,index,&size);
            values.insert(values.end(),{value,offset,size});
        }
    }
    GLint active=0;glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
    for(unsigned unit: {0u,10u,12u,13u}) {
        glActiveTexture(GL_TEXTURE0+unit);
        for(auto target: {GL_TEXTURE_BINDING_2D,GL_TEXTURE_BINDING_3D}) {
            GLint value=0;glGetIntegerv(target,&value);values.push_back(value);
        }
        GLint sampler=0;glGetIntegeri_v(GL_SAMPLER_BINDING,unit,&sampler);values.push_back(sampler);
    }
    glActiveTexture(active);return values;
}
struct Fixture {
    static constexpr unsigned Width=960,Height=600;
    GraphicsDataMisc data{};
    Ge::Time time;
    Ge::GraphiquePipelineManager pipelines;
    Ge::RenderingEngine renderer;
    ptrClass pointers;
    std::array<GLuint,4> buffers{};
    std::array<GLuint,3> textures{};
    GLuint sampler=0,vao=0,fbo=0;
    glm::dvec3 cameraEye{0};
    Fixture() {
        pointers={&pipelines,&renderer,&data,&time};Ge::Engine::pointers=&pointers;
        Ge::RenderingEngine::attach(pipelines,&data);
        data.str_width=Width;data.str_height=Height;
        glGenBuffers(buffers.size(),buffers.data());
        std::array<float,1024> zeros{};
        for(auto buffer:buffers) {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffer);
            glBufferData(GL_SHADER_STORAGE_BUFFER,sizeof zeros,zeros.data(),GL_DYNAMIC_DRAW);
        }
        camera();
        glGenTextures(textures.size(),textures.data());
        for(unsigned i=0;i<textures.size();++i) {
            const auto target=i==2?GL_TEXTURE_3D:GL_TEXTURE_2D;
            glBindTexture(target,textures[i]);
            if(i==2) glTexImage3D(target,0,GL_RGBA32F,1,1,1,0,GL_RGBA,GL_FLOAT,zeros.data());
            else glTexImage2D(target,0,GL_RGBA32F,Width,Height,0,GL_RGBA,GL_FLOAT,nullptr);
            glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
            glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        }
        opaqueDepth(-10000.f);
        renderer.framebuffer.position=textures[0];
        renderer.atmosphere.buffer=buffers[3];renderer.atmosphere.volume=textures[2];
        glGenFramebuffers(1,&fbo);glBindFramebuffer(GL_FRAMEBUFFER,fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,textures[1],0);
        require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"Trail fixture framebuffer");
        glViewport(0,0,Width,Height);glDisable(GL_DEPTH_TEST);
        glGenVertexArrays(1,&vao);glGenSamplers(1,&sampler);
        glSamplerParameteri(sampler,GL_TEXTURE_MIN_FILTER,GL_NEAREST);
        glSamplerParameteri(sampler,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        bind();checkGL("fixture");
    }
    void camera(glm::vec3 eye={},glm::vec3 target={0,0,-20}) {
        cameraEye=glm::dvec3(eye);
        std::array<float,52> words{};
        const glm::mat4 view=glm::lookAt(eye,target,glm::vec3(0,1,0));
        const glm::mat4 inverse=glm::inverse(view);
        const glm::mat4 projection=glm::perspective(glm::radians(60.f),float(Width)/Height,.1f,50000.f);
        for(unsigned i=0;i<3;++i) words[i]=eye[i];
        std::copy_n(&view[0][0],16,words.data()+4);
        std::copy_n(&inverse[0][0],16,words.data()+20);
        std::copy_n(&projection[0][0],16,words.data()+36);
        glNamedBufferSubData(buffers[0],1024,sizeof words,words.data());
    }
    void opaqueDepth(float depth,float marker=0) {
        const float value[4]={depth,marker,0,0};glClearTexImage(textures[0],0,GL_RGBA,GL_FLOAT,value);
    }
    void bind() {
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER,0,buffers[0],1024,208);
        glBindBufferRange(GL_SHADER_STORAGE_BUFFER,6,buffers[1],1024,128);
        glBindBufferRange(GL_UNIFORM_BUFFER,6,buffers[2],1024,512);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[3]);glBindBuffer(GL_UNIFORM_BUFFER,buffers[3]);
        for(unsigned unit: {0u,10u,12u,13u}) {
            glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,textures[0]);
            glBindTexture(GL_TEXTURE_3D,textures[2]);glBindSampler(unit,sampler);
        }
        glActiveTexture(GL_TEXTURE4);glBindVertexArray(vao);glUseProgram(0);
        glEnable(GL_CULL_FACE);glEnable(GL_BLEND);glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
        glBlendEquationSeparate(GL_FUNC_ADD,GL_FUNC_ADD);glDepthMask(GL_TRUE);
    }
    ~Fixture() {
        glUseProgram(0);glDeleteSamplers(1,&sampler);glDeleteVertexArrays(1,&vao);
        glDeleteFramebuffers(1,&fbo);glDeleteTextures(textures.size(),textures.data());
        glDeleteBuffers(buffers.size(),buffers.data());Ge::Engine::pointers=nullptr;
    }
};
struct Image {
    std::vector<float> rgba;
    double energy=0,green=0,red=0,blue=0;
    float peak=0;
    Image():rgba(Fixture::Width*Fixture::Height*4) {
        glReadPixels(0,0,Fixture::Width,Fixture::Height,GL_RGBA,GL_FLOAT,rgba.data());
        for(unsigned i=0;i<rgba.size();i+=4) {
            for(unsigned k=0;k<4;++k) require(std::isfinite(rgba[i+k]) && rgba[i+k]>=0,"Invalid trail raster output");
            red+=rgba[i];green+=rgba[i+1];blue+=rgba[i+2];peak=std::max(peak,rgba[i+1]);
        }
        energy=red+green+blue;
    }
    void save(const char* path) const {
        std::ofstream image(path,std::ios::binary);require(bool(image),"Cannot write trail preview");
        image<<"P6\n"<<Fixture::Width<<" "<<Fixture::Height<<"\n255\n";
        for(unsigned row=Fixture::Height;row--;) for(unsigned x=0;x<Fixture::Width;++x) {
            unsigned char pixel[3];
            for(unsigned k=0;k<3;++k) {
                // Fixed Reinhard display mapping plus gamma; no test-only gain.
                const float v=rgba[(row*Fixture::Width+x)*4+k];
                pixel[k]=static_cast<unsigned char>(255*std::pow(v/(1+v),1.f/2.2f)+.5f);
            }
            image.write(reinterpret_cast<const char*>(pixel),3);
        }
    }
};

void run()
{
 using namespace EnduranceMeteor;
 Fixture f;MeteorShowerEffects effects;
 require(f.renderer.callbacks.empty(),"Construction registered an inactive event");
 require(!effects.initialize(nullptr),"Accepted missing renderer");
 require(effects.initialize(&f.pointers),effects.error().c_str());
 require(f.renderer.callbacks.empty()&&!effects.active(),"Initialization drew an inactive effect");
 require(effects.stats().bufferBytes<90000,"Unbounded effects GPU memory");
 auto render=[&]() {
  f.bind();glClearColor(.10f,.15f,.23f,1);glClear(GL_COLOR_BUFFER_BIT);
  bool depth=true;const auto before=state();const auto calls=effects.stats().drawCalls;
  f.renderer.render(&depth);
  require(state()==before,"Meteor draw leaked graphics bindings or blend state");
  require(effects.stats().drawCalls-calls<=4,"Meteor effects exceeded four batched draws");
  if(effects.stats().drawCalls>calls){GLboolean mask=GL_TRUE;glGetBooleanv(GL_DEPTH_WRITEMASK,&mask);require(!depth&&!mask,"Meteor depth protocol mismatch");}
  checkGL("meteor render");
 };
 auto advance=[&](float dt,const FlightEmitter* heads,std::size_t count,const glm::dvec3& listener=glm::dvec3(0)) {
  const auto before=state();effects.update(dt,heads,count,{7,0,3},f.cameraEye+listener);
  require(state()==before,"Meteor update touched render state");checkGL("meteor update");
 };
 render();require(effects.stats().drawCalls==0&&effects.stats().uploads==0,"Inactive effects perform GPU work");
 FlightEmitter head;head.id=1;head.diameter=80;head.velocity={260,-180,-20};
 for(unsigned i=0;i<240;++i){head.position={double(i)*260/60-900,700-double(i)*180/60,-1700-double(i)*20/60};advance(1.f/60,&head,1);}
 f.camera({0,0,0},{-180,230,-1780});render();
 Image flight;
 unsigned dark=0,bright=0;
 for(unsigned i=0;i<flight.rgba.size();i+=4){if(flight.rgba[i]<.08f&&flight.rgba[i+1]<.12f)++dark;if(flight.rgba[i]>.7f&&flight.rgba[i]>flight.rgba[i+2]*2)++bright;}
 require(dark>100&&bright>100,"Flight lacks dark smoke or orange emissive fire");
 require(flight.peak>1.0f,"Meteor flame did not retain HDR light");
 if(const char* directory=std::getenv("ENDURANCE_METEOR_EFFECT_PREVIEW"))flight.save((std::string(directory)+"/flight.ppm").c_str());
 // The compact opaque view-depth must suppress fire AND soot, not only hardware depth.
 f.opaqueDepth(-.01f);render();Image hidden;
 for(unsigned i=0;i<hidden.rgba.size();i+=4)require(std::abs(hidden.rgba[i]-.10f)<1.e-6f,"Meteor effects render through foreground");
 f.opaqueDepth(-.01f,-2.f);render();require(Image().peak>1.f,"Sky marker occluded meteor flame");f.opaqueDepth(-10000);
 effects.clear();require(!effects.active()&&f.renderer.callbacks.empty(),"Clear retained active effects");
 Endurance::sceneCameraEffects().clear();
 ImpactEffect impact;impact.id=123;impact.position={0,-120,-1300};impact.diameter=160;impact.seed=42;
 require(effects.impact(impact,{}),"Valid impact refused");
 require(!effects.impact(impact,{}),"Duplicate impact was replayed");
 require(Endurance::sceneCameraEffects().liveCount()==1,"Impact did not submit one bounded camera shake");
 f.camera({0,800,400},{0,-100,-1300});advance(.25f,nullptr,0);render();Image blast;
 require(blast.peak>1.f,"Impact lacks an HDR flash/ring");
 if(const char* directory=std::getenv("ENDURANCE_METEOR_EFFECT_PREVIEW"))blast.save((std::string(directory)+"/impact.ppm").c_str());
 advance(2.f,nullptr,0);render();
 if(const char* directory=std::getenv("ENDURANCE_METEOR_EFFECT_PREVIEW"))Image().save((std::string(directory)+"/impact-smoke.ppm").c_str());
 require(effects.stats().impacts==1,"Impact disappeared before cloud drainage");
 advance(30.f,nullptr,0);render();require(!effects.active()&&f.renderer.callbacks.empty(),"Expired event retained callbacks or clouds");
 // Maximum size/density stays within fixed storage and draw budgets; finite raster.
 std::array<FlightEmitter,48> many;
 for(unsigned i=0;i<many.size();++i){many[i].id=1000+i;many[i].diameter=i%2?1000:20;many[i].position={double(i%8)*200-700,600+double(i/8)*150,-6000};many[i].velocity={220,-300,-50};}
 f.camera({0,0,0},{0,100,-6000});
 for(unsigned frame=0;frame<120;++frame){for(auto& meteor:many)meteor.position+=glm::dvec3(meteor.velocity)/60.;advance(1.f/60,many.data(),many.size());}
 require(effects.stats().flights<=MeteorShowerEffects::MaxFlights&&effects.stats().smokeKnots<=MeteorShowerEffects::MaxSmokeKnots,"Flight/smoke pool overflow");
 f.camera({0,0,0},{0,100,-6000});render();Image giant;
 unsigned white=0;for(unsigned i=0;i<giant.rgba.size();i+=4)if(giant.rgba[i]>3.f&&giant.rgba[i+1]>3.f)++white;
 require(white<Fixture::Width*Fixture::Height/3,"Large meteors create opaque whiteout cards");
 if(const char* directory=std::getenv("ENDURANCE_METEOR_EFFECT_PREVIEW"))giant.save((std::string(directory)+"/shower.ppm").c_str());
 // Small smoke persists beyond its old ~3s lifetime; a 1000m trail survives
 // for the capped 27s. Saturation must not shorten either authored lifetime.
 effects.clear();
 head.id=7001;head.diameter=20;head.position={0,0,-3000};head.velocity={0,-600,0};
 advance(0,&head,1);require(effects.stats().smokeKnots==1,"Smoke birth missing");
 advance(9.f,nullptr,0);require(effects.stats().smokeKnots==1,"Small smoke did not live three times longer");
 advance(1.f,nullptr,0);require(!effects.active(),"Small smoke exceeded its finite lifetime");
 head.id=7002;head.diameter=1000;advance(0,&head,1);
 advance(26.f,nullptr,0);require(effects.stats().smokeKnots==1,"Giant trail expired before 27 seconds");
 advance(1.1f,nullptr,0);require(!effects.active(),"Giant smoke did not drain");
 // Filling the pool may refuse new knots, but must never recycle living ones.
 effects.clear();const auto admittedBefore=effects.stats().emittedSmoke;
 for(auto& meteor:many){meteor.diameter=1000;meteor.position={0,0,-3000};}
 for(unsigned tick=0;tick<30;++tick)advance(.24f,many.data(),many.size());
 require(effects.stats().smokeKnots==MeteorShowerEffects::MaxSmokeKnots,"Smoke saturation fixture did not fill the pool");
 require(effects.stats().emittedSmoke-admittedBefore==MeteorShowerEffects::MaxSmokeKnots,"Saturation recycled live smoke");
 advance(10.f,nullptr,0);require(effects.stats().smokeKnots==MeteorShowerEffects::MaxSmokeKnots,"Full pool shortened smoke lifetime");
 advance(30.f,nullptr,0);require(!effects.active(),"Saturated smoke pool did not drain");
 // Representative default shower: three meteors every3s,600m/s,3500m launch
 // height. The bounded pool must retain old clouds without starving new ones.
 effects.clear();
 const auto droppedBefore=effects.stats().dropped;
 std::array<FlightEmitter,12> normalShower{};
 unsigned peakSmoke=0;
 for(unsigned tick=0;tick<3600;++tick) {
  if(tick%180==0) for(unsigned j=0;j<3;++j) {
   const unsigned generation=tick/180*3+j;
   auto& meteor=normalShower[generation%normalShower.size()];
   meteor.id=20000+generation;
   const float u=float((generation*37u)%101u)/100.f;
   meteor.diameter=20.f*std::pow(50.f,u*u);
   meteor.position={double(j)*1300-1300,3500,-3500};meteor.velocity={300,-520,0};
  }
  std::array<FlightEmitter,12> flying{};unsigned count=0;
  for(auto& meteor:normalShower) if(meteor.id) {
   meteor.position+=glm::dvec3(meteor.velocity)/60.;
   if(meteor.position.y<0)meteor={};else flying[count++]=meteor;
  }
  advance(1.f/60,flying.data(),count);peakSmoke=std::max(peakSmoke,effects.stats().smokeKnots);
 }
 require(effects.stats().dropped==droppedBefore,"Default shower starves new smoke before old clouds expire");
 require(peakSmoke<=MeteorShowerEffects::MaxSmokeKnots,"Smoke pool overflow");
 std::cout<<"Default shower peak smoke knots: "<<peakSmoke<<'\n';
 effects.clear();
 // The actual upload/draw must preserve sub-metre geometry at1e9m.
 f.camera({0,0,0},{0,0,-1200});
 auto shiftedImpact=[&](glm::dvec3 offset) {
  effects.clear();impact.id=321;impact.position=glm::dvec3(.125,-40.375,-1200.25)+offset;
  effects.impact(impact,offset);advance(.25f,nullptr,0,offset);render();return Image();
 };
 const auto near=shiftedImpact({0,0,0}),far=shiftedImpact({1.e9,-1.e9,1.e9});
 float discrepancy=0;
 for(std::size_t i=0;i<near.rgba.size();++i)discrepancy=std::max(discrepancy,std::abs(near.rgba[i]-far.rgba[i]));
 require(discrepancy<.0001f,"Far-world effects lost precise relative coordinates");
 effects.clear();
 for(unsigned i=0;i<64;++i){impact.id=9000+i;effects.impact(impact,{});}
 require(effects.stats().impacts<=16&&Endurance::sceneCameraEffects().liveCount()<=Endurance::CameraEffects::MaxImpacts,"Impact pools exceeded fixed bounds");
 effects.release();effects.release();
 require(f.renderer.callbacks.empty()&&f.pipelines.GetPipelines().empty(),"Event teardown leaked pipelines/callbacks");
 require(effects.initialize(&f.pointers),"Cannot restart effects");require(!effects.active(),"Restart preserved old effects");effects.release();
 std::cout<<"PASS meteor effects: bounded native GPU batches, dormant zero work, fire/black smoke, impact ring/plume, depth/state, HDR, drainage and cleanup\n";
}
}
extern "C" __attribute__((visibility("default"))) int meteor_effects_validate(const char* root)
{
 const auto previous=std::filesystem::current_path();
 try
 {
  glewExperimental=GL_TRUE;const auto status=glewInit();require(status==GLEW_OK||status==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW");
  while(glGetError()!=GL_NO_ERROR){}
  std::filesystem::current_path(std::filesystem::path(root)/"ENDURANCE");run();std::filesystem::current_path(previous);return 1;
 }
 catch(const std::exception& e){std::filesystem::current_path(previous);std::cerr<<"Meteor effects test: "<<e.what()<<'\n';return 0;}
}
