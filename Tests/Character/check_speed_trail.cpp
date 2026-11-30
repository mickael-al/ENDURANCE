// The trail, its GL allocation, shader compiler and rasterization stay real.
// Scene services use the existing particle fixture. Readbacks are test-only.
#include "glcore.hpp"
#include "EnduranceSpeedTrail.hpp"
#include "EnduranceSpeedTrailHistory.hpp"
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
        std::array<float,52> words{};
        const glm::mat4 view=glm::lookAt(eye,target,glm::vec3(0,1,0));
        const glm::mat4 inverse=glm::inverse(view);
        const glm::mat4 projection=glm::perspective(glm::radians(60.f),float(Width)/Height,.1f,1000.f);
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
struct Record { std::array<float,16> words; };
unsigned drawCount=0,allocations=0,uploads=0;
GLuint drawnBuffer=0,drawnProgram=0,drawnVao=0;
GLsizei drawnVertices=0,drawnInstances=0;
glm::vec3 drawnAnchor{};
float drawnTime=0;
std::array<float,4> drawnSettings{};
std::vector<Record> records,previewRecords;
glm::vec3 previewAnchor{};
float previewTime=0;
std::array<float,4> previewSettings{};
GLsizei previewVertices=0,previewInstances=0;
PFNGLDRAWARRAYSINSTANCEDPROC originalDraw;
PFNGLNAMEDBUFFERDATAPROC originalNamedData;
PFNGLBUFFERDATAPROC originalData;
PFNGLNAMEDBUFFERSTORAGEPROC originalNamedStorage;
PFNGLBUFFERSTORAGEPROC originalStorage;
PFNGLNAMEDBUFFERSUBDATAPROC originalNamedSubData;
PFNGLBUFFERSUBDATAPROC originalSubData;
void GLAPIENTRY namedDataHook(GLuint b,GLsizeiptr n,const void* p,GLenum u) { ++allocations;originalNamedData(b,n,p,u); }
void GLAPIENTRY dataHook(GLenum t,GLsizeiptr n,const void* p,GLenum u) { ++allocations;originalData(t,n,p,u); }
void GLAPIENTRY namedStorageHook(GLuint b,GLsizeiptr n,const void* p,GLbitfield u) { ++allocations;originalNamedStorage(b,n,p,u); }
void GLAPIENTRY storageHook(GLenum t,GLsizeiptr n,const void* p,GLbitfield u) { ++allocations;originalStorage(t,n,p,u); }
void GLAPIENTRY namedSubDataHook(GLuint b,GLintptr o,GLsizeiptr n,const void* p) { ++uploads;originalNamedSubData(b,o,n,p); }
void GLAPIENTRY subDataHook(GLenum t,GLintptr o,GLsizeiptr n,const void* p) { ++uploads;originalSubData(t,o,n,p); }
void GLAPIENTRY drawHook(GLenum mode,GLint first,GLsizei count,GLsizei instances) {
    require(mode==GL_TRIANGLE_STRIP && first==0 && count>=12 && count<=12*127,"Unbounded/non-ribbon trail draw");
    require(instances==16,"Trail must draw sixteen filaments in one call");
    ++drawCount;drawnVertices=count;drawnInstances=instances;
    GLint buffer=0,program=0,vao=0,pointCount=0;
    glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,6,&buffer);
    glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
    drawnBuffer=GLuint(buffer);drawnProgram=GLuint(program);drawnVao=GLuint(vao);
    glGetUniformiv(drawnProgram,glGetUniformLocation(drawnProgram,"uTrailPointCount"),&pointCount);
    require(pointCount>=2 && pointCount<=128,"Trail upload exceeds fixed point budget");
    records.resize(pointCount);
    glGetNamedBufferSubData(drawnBuffer,0,records.size()*sizeof(Record),records.data());
    const GLint anchor=glGetUniformLocation(drawnProgram,"uTrailAnchor");
    require(anchor>=0,"Trail has no stable local anchor");
    glGetUniformfv(drawnProgram,anchor,&drawnAnchor.x);
    glGetUniformfv(drawnProgram,glGetUniformLocation(drawnProgram,"uTrailTime"),&drawnTime);
    glGetUniformfv(drawnProgram,glGetUniformLocation(drawnProgram,"uTrailSettings"),drawnSettings.data());
    for(const auto& r:records) for(float v:r.words) require(std::isfinite(v),"Nonfinite trail upload");
    originalDraw(mode,first,count,instances);
}
struct Hooks {
    Hooks() {
        originalDraw=__glewDrawArraysInstanced;__glewDrawArraysInstanced=drawHook;
        originalNamedData=__glewNamedBufferData;__glewNamedBufferData=namedDataHook;
        originalData=__glewBufferData;__glewBufferData=dataHook;
        originalNamedStorage=__glewNamedBufferStorage;__glewNamedBufferStorage=namedStorageHook;
        originalStorage=__glewBufferStorage;__glewBufferStorage=storageHook;
        originalNamedSubData=__glewNamedBufferSubData;__glewNamedBufferSubData=namedSubDataHook;
        originalSubData=__glewBufferSubData;__glewBufferSubData=subDataHook;
    }
    ~Hooks() {
        __glewDrawArraysInstanced=originalDraw;__glewNamedBufferData=originalNamedData;
        __glewBufferData=originalData;__glewNamedBufferStorage=originalNamedStorage;
        __glewBufferStorage=originalStorage;__glewNamedBufferSubData=originalNamedSubData;
        __glewBufferSubData=originalSubData;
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

void run() {
    Fixture f;EnduranceSpeedTrail trail;
    require(!trail.initialize(nullptr),"Trail accepted null services");
    const bool initialized=trail.initialize(&f.pointers);
    require(initialized,trail.error().c_str());
    require(trail.stats().bufferBytes>0 && trail.stats().bufferBytes<=128*64,"Trail GPU storage is not bounded");
    Hooks hooks;f.bind();
    auto update=[&](float speed,glm::dvec3 position,double dt=1./120) {
        EnduranceCharacter::SpeedTrailInput input{};
        input.position=position;input.speed=speed;input.maximumSpeed=40.f;
        const auto before=state();const auto allocated=allocations;
        trail.update(input,float(dt));
        require(state()==before,"Trail update leaked GL state");
        require(allocations==allocated,"Trail allocated GPU storage during update");checkGL("trail update");
    };
    auto render=[&](bool alreadyTransparent=false) {
        f.bind();glClearColor(0,0,0,0);glClear(GL_COLOR_BUFFER_BIT);
        bool depth=!alreadyTransparent;if(alreadyTransparent) glDepthMask(GL_FALSE);
        const auto before=state();const auto draws=drawCount,allocated=allocations;
        f.renderer.render(&depth);
        require(state()==before,"Trail draw leaked bindings/ranges/texture/blend/cull state");
        require(drawCount-draws<=1,"Trail used multiple draw calls");
        require(allocations==allocated,"Trail allocated GPU storage during rendering");
        if(drawCount!=draws) {
            GLboolean mask=GL_TRUE;glGetBooleanv(GL_DEPTH_WRITEMASK,&mask);
            require(!depth && mask==GL_FALSE,"Trail broke shared transparent depth-write protocol");
        }
        checkGL("trail draw");
    };
    const auto dormantUploads=uploads;
    for(float speed: {0.f,25.f,37.99f,38.f}) for(unsigned i=0;i<6;++i) { update(speed,{double(i)*.1,0,-20});render(); }
    require(drawCount==0 && uploads==dormantUploads && f.renderer.callbacks.empty(),"Dormant trail performs callback/upload/draw work");
    for(const glm::vec3 sun: {glm::vec3(0,1,0),glm::vec3(1,0,0),glm::vec3(0)}) {
        f.renderer.atmosphere.toSun=sun;
        for(unsigned i=0;i<12;++i) {update(40.f,{double(i)/3,0,-20});render();}
        require(drawCount==0 && uploads==dormantUploads && f.renderer.callbacks.empty() && !trail.stats().pointCount,
            "Daylight/horizon/missing sun enables trail work at maximum speed");
    }
    f.renderer.atmosphere.toSun={0,-1,0};
    for(unsigned i=0;i<60;++i) update(39.f,{double(i)*39/120-10,0,-20});
    render();require(drawCount && f.renderer.callbacks.size()==1,"Last-five-percent speed band failed to activate trail");
    const GLuint buffer=drawnBuffer;
    require(std::any_of(records.begin(),records.end(),[](const Record& r){ return r.words[7]>.1f && r.words[7]<.99f; }),
        "Activation band does not ramp its emission strength");
    trail.clear();require(f.renderer.callbacks.empty() && !trail.stats().pointCount,"Clear retained old trail");
    auto straight=[&]() { trail.clear();for(unsigned i=0;i<90;++i) update(40.f,{double(i)*40/120-20,0,-20});render(); };
    straight();require(drawnBuffer==buffer,"Trail replaced fixed GPU storage");
    const Image full;
    require(full.energy>0 && full.green>full.red*2 && full.green>full.blue*1.2,"Trail does not produce green emissive light");
    constexpr float halfTwilight=.10452846f*.5f;
    f.renderer.atmosphere.toSun={std::sqrt(1-halfTwilight*halfTwilight),-halfTwilight,0};
    straight();
    require(std::abs(drawnSettings[3]-.25f)<.0001f && Image().energy>full.energy*.49 && Image().energy<full.energy*.51,
        "Sun angle does not smoothly fade the whole trail at twilight");
    require(trail.settings.intensity==.5f,"Night fade mutated the authored glow setting");
    const auto nightUploads=uploads,nightDraws=drawCount;
    f.renderer.atmosphere.toSun={0,1,0};
    update(40.f,{89.*40/120-20,0,-20});render();
    require(f.renderer.callbacks.empty() && !trail.stats().pointCount && uploads==nightUploads && drawCount==nightDraws,
        "Sunrise retains an old tail or performs a daytime upload/draw");
    f.renderer.atmosphere.toSun={0,-1,0}; straight();
    require(drawnBuffer==buffer && std::abs(drawnSettings[3]-.5f)<.0001f,"Nightfall failed to reuse resources and restore authored glow");
    const auto shortPoints=records.size(); const auto shortVertices=drawnVertices;
    require(shortPoints>=79 && shortPoints<=82,"Short trail lost its spatial sampling density");
    trail.settings.maxLength=24; straight();
    require(std::abs(int(records.size())-int(shortPoints))<=1 && std::abs(drawnVertices-shortVertices)<=12,
        "Shortening the trail removed geometry instead of concentrating it");
    trail.settings.maxLength=8; trail.settings.intensity=8; straight();
    require(Image().peak>1,"Trail shader clamps HDR radiance");
    trail.settings.intensity=.5f; straight();
    render(true);require(Image().energy>0,"Trail fails when earlier transparency already disabled depth writes");
    f.opaqueDepth(-.01f);render();require(Image().energy==0,"Trail renders through opaque foreground");
    f.opaqueDepth(-.01f,-2.f);render();require(Image().energy>0,"Sky marker incorrectly occludes trail");
    f.opaqueDepth(-20.15f);render();const double soft=Image().energy;
    require(soft>0 && soft<full.energy*.95,"Trail has no soft intersection fade");
    f.opaqueDepth(-21.5f);render();require(Image().energy>soft,"Trail depth fade is not monotonic");
    f.opaqueDepth(-10000.f);render();const double beforeStop=Image().energy;
    update(37.f,{89.*40/120-20,0,-20});render();
    require(f.renderer.callbacks.size()==1 && Image().energy>beforeStop*.3,"Dropping below 38 pops the existing tail");
    for(unsigned i=0;i<24;++i) update(0.f,{89.*40/120-20,0,-20});
    render();require(Image().energy<beforeStop*.9,"Stopped tail does not fade with age");
    for(unsigned i=0;i<70;++i) update(0.f,{89.*40/120-20,0,-20});
    render();require(!trail.stats().pointCount && f.renderer.callbacks.empty(),"Expired trail retains points or callbacks");
    const auto quietUploads=uploads,quietDraws=drawCount;
    for(unsigned i=0;i<5;++i) {update(0.f,{});render();}
    require(uploads==quietUploads && drawCount==quietDraws,"Expired trail keeps uploading or drawing");

    // Native curved motion drives the preview and the shader-geometry oracle.
    trail.clear();constexpr double Radius=22;
    for(unsigned i=0;i<120;++i) {
        const double angle=(double(i)/120-.75)*40/Radius;
        update(40.f,{Radius*std::sin(angle),.6,-28+Radius*(1-std::cos(angle))});
    }
    f.camera({2,12,12},{-2,.6,-24});render();
    require(records.size()>8 && Image().energy>0,"Curved path has no visible trail");
    previewRecords=records;previewAnchor=drawnAnchor;previewTime=drawnTime;previewSettings=drawnSettings;
    previewVertices=drawnVertices;previewInstances=drawnInstances;
    const glm::dvec3 a(records.front().words[0],records.front().words[1],records.front().words[2]);
    const auto& back=records.back().words;const glm::dvec3 b(back[0],back[1],back[2]);
    double bend=0;for(const auto& r:records) {
        const glm::dvec3 p(r.words[0],r.words[1],r.words[2]);
        bend=std::max(bend,glm::length(glm::cross(p-a,b-a))/glm::length(b-a));
    }
    require(bend>.25,"Trail history reduced a curved path to a straight velocity streak");
    if(const char* path=std::getenv("ENDURANCE_SPEED_TRAIL_PREVIEW")) Image().save(path);

    // An unannounced large displacement must also break history, not bridge it.
    update(40.f,{1000000,100,-1000000});render();
    require(f.renderer.callbacks.empty(),"Teleport draws a bridge to the old trail");
    for(unsigned i=1;i<8;++i) update(40.f,{1000000+double(i)/3,100,-1000000});
    render();require(!records.empty(),"Trail did not restart after teleport");
    for(const auto& r:records) require(std::abs(r.words[0])<300 && std::abs(r.words[1])<300 && std::abs(r.words[2])<300,
        "Large-world trail upload lost its nearby local anchor");
    trail.clear();render();require(f.renderer.callbacks.empty(),"Explicit teleport clear kept a callback");
    straight();update(40.f,{std::numeric_limits<double>::infinity(),0,0});render();
    require(f.renderer.callbacks.empty(),"Nonfinite input retains live trail");
    straight();const auto resource=drawnBuffer,program=drawnProgram,vao=drawnVao;
    trail.release();trail.release();
    require(f.renderer.callbacks.empty() && f.pipelines.GetPipelines().empty(),"Trail release retained callback/pipeline");
    require(!glIsBuffer(resource) && !glIsVertexArray(vao),"Trail release leaked GL objects");
    if(glIsProgram(program)) {GLint deleted=0;glGetProgramiv(program,GL_DELETE_STATUS,&deleted);require(deleted,"Trail program not deleted");}
    require(trail.initialize(&f.pointers),"Trail reinitialization failed");
    require(f.renderer.callbacks.empty(),"Reinitialization restored stale trail");trail.release();checkGL("trail cleanup");
    std::cout<<"PASS speed trail: dormant/daylight zero work; twilight fade; 38-40 m/s ramp; bounded draw/storage; tail fade; "
        "teleport/clear; GL state/depth-write protocol; occlusion/soft depth; HDR green; cleanup\n";
}
}
extern "C" __attribute__((visibility("default"))) int speed_trail_validate(const char* root) {
    const auto previous=std::filesystem::current_path();
    try {
        glewExperimental=GL_TRUE;const auto status=glewInit();
        require(status==GLEW_OK || status==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW initialization");
        while(glGetError()!=GL_NO_ERROR) {}
        std::filesystem::current_path(std::filesystem::path(root)/"ENDURANCE");
        run();std::filesystem::current_path(previous);return 1;
    } catch(const std::exception& e) {
        std::filesystem::current_path(previous);std::cerr<<"Native speed trail test: "<<e.what()<<'\n';return 0;
    }
}
// Export actual class-uploaded preview records to the transform-feedback test.
extern "C" __attribute__((visibility("default"))) int speed_trail_capture(float* points,float* uniforms,int* counts) {
    std::copy_n(reinterpret_cast<const float*>(previewRecords.data()),previewRecords.size()*16,points);
    std::copy_n(&previewAnchor.x,3,uniforms);uniforms[3]=previewTime;
    std::copy(previewSettings.begin(),previewSettings.end(),uniforms+4);
    counts[0]=int(previewRecords.size());counts[1]=previewVertices;counts[2]=previewInstances;
    return counts[0];
}
