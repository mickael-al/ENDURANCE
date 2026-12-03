#pragma once
// Real GL and production renderer/frame; these are only scene service seams.
#include "glcore.hpp"
#include "CustomRenderer.hpp"
#include "ShaderCompilation.hpp"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <regex>
#include <string>
#include <vector>
#include <stdexcept>
namespace MeteorRenderFixture
{
inline std::string source(const std::filesystem::path& path)
{
    std::ifstream file(path);if(!file)throw std::runtime_error("Missing shader "+path.string());
    std::ostringstream stream;stream<<file.rdbuf();std::string value=stream.str(),out;
    std::regex pattern(R"re(#include\s+"([^"]+)")re");std::smatch match;
    while(std::regex_search(value,match,pattern))
    {out+=match.prefix().str()+source(path.parent_path()/match[1].str());value=match.suffix().str();}
    return out+value;
}
inline GLuint shader(GLenum type,std::string text,const std::string& defines)
{
    auto line=text.find('\n');text.insert(line+1,defines);
    GLuint result=glCreateShader(type);const char* ptr=text.c_str();glShaderSource(result,1,&ptr,nullptr);glCompileShader(result);
    GLint ok=0;glGetShaderiv(result,GL_COMPILE_STATUS,&ok);
    if(!ok){char log[8192];glGetShaderInfoLog(result,sizeof log,nullptr,log);throw std::runtime_error(log);}return result;
}
}
namespace Ge
{
class GObject
{
public:
    GObject* parent=nullptr;glm::vec3 localPosition{0},localScale{1};glm::quat localRotation{1,0,0,0};
    glm::mat4 world()const{return (parent?parent->world():glm::mat4(1))*glm::translate(glm::mat4(1),localPosition)*glm::mat4_cast(localRotation)*glm::scale(glm::mat4(1),localScale);}
    glm::vec3 getPosition()const{return glm::vec3(world()[3]);}
    glm::quat getRotation()const{return parent?parent->getRotation()*localRotation:localRotation;}
    glm::vec3 getScale()const{return parent?parent->getScale()*localScale:localScale;}
    glm::vec3 getLocalPosition()const{return localPosition;}
    glm::quat getLocalRotation()const{return localRotation;}
    glm::vec3 getLocalScale()const{return localScale;}
    GObject* getParent()const{return parent;}
    void setName(const std::string&){}
};
class Empty:public GObject{};
class Camera:public GObject
{
public:
    glm::mat4 projection=glm::perspective(glm::radians(100.f),1.f,.1f,50000.f);
    glm::mat4 getViewMatrix()const{return glm::inverse(world());}
    glm::mat4 getProjectionMatrix()const{return projection;}
};
class CameraManager
{
public:Camera* current=nullptr;Camera* getCurrentCamera()const{return current;}
};
class Lights
{
public:bool isActive()const{return true;}unsigned getIndex()const{return 0;}glm::vec3 getPosition()const{return {};}
};
class LightManager
{
public:
    glm::mat4 clip{1};
    std::vector<Lights*> lights;
    std::size_t shadowMatrixCount()const{return 1;}
    const std::vector<Lights*>& getLights()const{return lights;}
    bool getRelativeShadowMatrix(unsigned layer,const glm::dvec3&,glm::mat4& out)const
    {if(layer)return false;out=clip;return true;}
};
class Materials
{
public:std::vector<unsigned> buffers;std::vector<unsigned>& getAditionalSSBO(){return buffers;}
};
class GraphiquePipeline
{
public:
    GLuint program=0;std::string error;
    GraphiquePipeline(const std::string& frag,const std::string& vert,const std::string& defines)
    {
        auto vs=MeteorRenderFixture::shader(GL_VERTEX_SHADER,MeteorRenderFixture::source(vert),defines);
        auto fs=MeteorRenderFixture::shader(GL_FRAGMENT_SHADER,MeteorRenderFixture::source(frag),defines);
        program=glCreateProgram();glAttachShader(program,vs);glAttachShader(program,fs);glLinkProgram(program);
        glDeleteShader(vs);glDeleteShader(fs);GLint ok=0;glGetProgramiv(program,GL_LINK_STATUS,&ok);
        if(!ok){char log[8192];glGetProgramInfoLog(program,sizeof log,nullptr,log);error=log;glDeleteProgram(program);program=0;}
    }
    ~GraphiquePipeline(){glDeleteProgram(program);}
    bool isValid()const{return program!=0;}const std::string& getLastError()const{return error;}
    unsigned getProgram()const{return program;}
    int getShadowOffsetLocation()const{return glGetUniformLocation(program,"offsetShadow");}
};
class GraphiquePipelineManager
{
public:
    std::vector<CustomRenderer*> renderers;unsigned lighting=0;unsigned programs=0,cachedPrograms=0;
    bool prepareCameraRelativeLighting(){return true;}
    unsigned cameraRelativeLightingBuffer()const{return lighting;}
    void setCameraRelativeLightingBuffer(unsigned value){lighting=value;}
    void addCustomRenderer(CustomRenderer* value){renderers.push_back(value);}
    void removeCustomRenderer(CustomRenderer* value){renderers.erase(std::remove(renderers.begin(),renderers.end(),value),renderers.end());}
    GraphiquePipeline* createPipeline(const std::string& frag,const std::string& vert,bool=false,bool=true,bool=false,int=1,const std::string& define="",const ShaderCacheOptions& cache={})
    {++programs;if(cache.enabled)++cachedPrograms;return new GraphiquePipeline(frag,vert,define);}
    void destroyPipeline(GraphiquePipeline* value){--programs;delete value;}
};
}
struct ptrClass
{
    Ge::GraphiquePipelineManager* graphiquePipelineManager=nullptr;
    Ge::CameraManager* cameraManager=nullptr;
    Ge::LightManager* lightManager=nullptr;
};
