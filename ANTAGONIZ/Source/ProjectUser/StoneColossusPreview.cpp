#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "StoneColossusPreview.hpp"
#include "glcore.hpp"
#include "glm/gtc/matrix_transform.hpp"
#include "glm/gtc/type_ptr.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>
namespace EnduranceColossus
{
namespace
{
constexpr std::size_t MaxPreviewBones=64;
bool finite(float value)
{
    std::uint32_t bits=0; std::memcpy(&bits,&value,sizeof(bits));
    return (bits&0x7f800000u)!=0x7f800000u;
}
float safe(float value,float fallback,float low,float high)
{ return std::clamp(finite(value)?value:fallback,low,high); }
glm::vec3 direction(float yaw,float pitch)
{
    const float y=glm::radians(yaw),p=glm::radians(pitch);
    return {std::cos(p)*std::sin(y),std::sin(p),std::cos(p)*std::cos(y)};
}
float srgb(float v)
{ return v<=.0031308f?v*12.92f:1.055f*std::pow(v,1.f/2.4f)-.055f; }
PreviewSettings sanitizeView(PreviewSettings s)
{
    s.width=std::clamp(s.width,64,2048); s.height=std::clamp(s.height,64,2048);
    s.lod=std::clamp(s.lod,0,int(LodCount)-1);
    s.yaw=std::fmod(safe(s.yaw,35,-1e6f,1e6f),360.f);
    s.pitch=safe(s.pitch,15,-80,85); s.distance=safe(s.distance,2.8f,1.3f,15.f);
    s.sunYaw=std::fmod(safe(s.sunYaw,-40,-1e6f,1e6f),360.f);
    s.sunElevation=safe(s.sunElevation,45,2,89);
    s.exposure=safe(s.exposure,1.2f,.1f,4.f);
    for(int i=0;i<3;++i) s.background[i]=safe(s.background[i],.05f,0,1);
    return s;
}
bool equal(const PreviewSettings& a,const PreviewSettings& b)
{
    return a.width==b.width && a.height==b.height && a.lod==b.lod &&
        a.yaw==b.yaw && a.pitch==b.pitch && a.distance==b.distance &&
        a.sunYaw==b.sunYaw && a.sunElevation==b.sunElevation && a.exposure==b.exposure &&
        a.background==b.background && a.wireframe==b.wireframe && a.normals==b.normals &&
        a.showGround==b.showGround && a.showBones==b.showBones;
}
bool equal(const std::vector<glm::mat4>& a,const std::vector<glm::mat4>& b)
{
    if(a.size()!=b.size()) return false;
    for(std::size_t i=0;i<a.size();++i) for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        if(a[i][c][r]!=b[i][c][r]) return false;
    return true;
}
bool validMatrices(const std::vector<glm::mat4>& a)
{
    for(const auto& matrix:a) for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        if(!finite(matrix[c][r])) return false;
    return true;
}
// Rendering happens inside the engine HUD; preserve its complete touched GL state.
class State final
{
public:
    State()
    {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFbo);
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_VIEWPORT,viewport.data());
        glGetIntegerv(GL_ACTIVE_TEXTURE,&activeTexture);
        for(unsigned i=0;i<2;++i)
        {
            glActiveTexture(GL_TEXTURE0+i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING,i,&samplers[i]);
        }
        glGetIntegerv(GL_DEPTH_FUNC,&depthFunc);
        glGetIntegerv(GL_CULL_FACE_MODE,&cullFace);
        glGetIntegerv(GL_FRONT_FACE,&frontFace);
        glGetBooleanv(GL_DEPTH_WRITEMASK,&depthMask);
        glGetBooleani_v(GL_COLOR_WRITEMASK,0,colorMask.data());
        blend=glIsEnabledi(GL_BLEND,0);
        glGetIntegerv(GL_POLYGON_MODE,polygonMode.data());
        glGetDoublev(GL_DEPTH_RANGE,depthRange.data());
        glGetIntegerv(GL_CLIP_ORIGIN,&clipOrigin);
        glGetIntegerv(GL_CLIP_DEPTH_MODE,&clipDepth);
        for(std::size_t i=0;i<caps.size();++i) enabled[i]=glIsEnabled(caps[i]);
        for(unsigned i=0;i<clipEnabled.size();++i) clipEnabled[i]=glIsEnabled(GL_CLIP_DISTANCE0+i);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpackBuffer);
        for(std::size_t i=0;i<pixelNames.size();++i) glGetIntegerv(pixelNames[i],&pixelValues[i]);
    }
    ~State()
    {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,static_cast<GLuint>(drawFbo));
        glBindFramebuffer(GL_READ_FRAMEBUFFER,static_cast<GLuint>(readFbo));
        glUseProgram(static_cast<GLuint>(program));
        glBindVertexArray(static_cast<GLuint>(vao));
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
        for(unsigned i=0;i<2;++i)
        {
            glActiveTexture(GL_TEXTURE0+i);
            glBindTexture(GL_TEXTURE_2D,static_cast<GLuint>(textures[i]));
            glBindSampler(i,static_cast<GLuint>(samplers[i]));
        }
        glActiveTexture(static_cast<GLenum>(activeTexture));
        glDepthFunc(static_cast<GLenum>(depthFunc)); glDepthMask(depthMask);
        glCullFace(static_cast<GLenum>(cullFace)); glFrontFace(static_cast<GLenum>(frontFace));
        glColorMaski(0,colorMask[0],colorMask[1],colorMask[2],colorMask[3]);
        if(blend) glEnablei(GL_BLEND,0); else glDisablei(GL_BLEND,0);
        glPolygonMode(GL_FRONT_AND_BACK,static_cast<GLenum>(polygonMode[0]));
        glDepthRange(depthRange[0],depthRange[1]);
        glClipControl(static_cast<GLenum>(clipOrigin),static_cast<GLenum>(clipDepth));
        for(std::size_t i=0;i<caps.size();++i)
            if(enabled[i]) glEnable(caps[i]); else glDisable(caps[i]);
        for(unsigned i=0;i<clipEnabled.size();++i)
            if(clipEnabled[i]) glEnable(GL_CLIP_DISTANCE0+i); else glDisable(GL_CLIP_DISTANCE0+i);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,static_cast<GLuint>(unpackBuffer));
        for(std::size_t i=0;i<pixelNames.size();++i) glPixelStorei(pixelNames[i],pixelValues[i]);
    }
    void transfer()
    {
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);
        for(GLenum name:pixelNames) glPixelStorei(name,name==GL_UNPACK_ALIGNMENT ? 1 : 0);
    }
    void draw()
    {
        glDisablei(GL_BLEND,0); glColorMaski(0,GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);
        for(GLenum cap:caps) glDisable(cap);
        for(unsigned i=0;i<clipEnabled.size();++i) glDisable(GL_CLIP_DISTANCE0+i);
        glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LESS); glDepthMask(GL_TRUE);
        glEnable(GL_CULL_FACE); glCullFace(GL_BACK); glFrontFace(GL_CCW);
        glDepthRange(0,1); glClipControl(GL_LOWER_LEFT,GL_NEGATIVE_ONE_TO_ONE);
        glBindSampler(0,0); glBindSampler(1,0);
        glActiveTexture(GL_TEXTURE0); glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
    }
private:
    GLint drawFbo=0,readFbo=0,program=0,vao=0,activeTexture=0;
    std::array<GLint,2> textures{},samplers{},polygonMode{};
    GLint depthFunc=0,clipOrigin=0,clipDepth=0,unpackBuffer=0,cullFace=0,frontFace=0;
    std::array<GLint,4> viewport{};
    std::array<GLdouble,2> depthRange{};
    GLboolean depthMask=GL_TRUE,blend=GL_FALSE;
    std::array<GLboolean,4> colorMask{};
    const std::array<GLenum,15> caps{{GL_DEPTH_TEST,GL_CULL_FACE,GL_SCISSOR_TEST,
        GL_STENCIL_TEST,GL_RASTERIZER_DISCARD,GL_FRAMEBUFFER_SRGB,GL_POLYGON_OFFSET_FILL,
        GL_POLYGON_OFFSET_LINE,GL_POLYGON_OFFSET_POINT,GL_SAMPLE_ALPHA_TO_COVERAGE,
        GL_SAMPLE_COVERAGE,GL_COLOR_LOGIC_OP,GL_SAMPLE_MASK,GL_SAMPLE_ALPHA_TO_ONE,GL_DITHER}};
    std::array<GLboolean,15> enabled{};
    std::array<GLboolean,8> clipEnabled{};
    const std::array<GLenum,8> pixelNames{{GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,
        GL_UNPACK_IMAGE_HEIGHT,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,
        GL_UNPACK_SKIP_IMAGES,GL_UNPACK_SWAP_BYTES,GL_UNPACK_LSB_FIRST}};
    std::array<GLint,8> pixelValues{};
};

const char* vertexSource=R"GLSL(
layout(location=0) in vec3 aPosition;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec4 aColor;
layout(location=3) in uvec4 aJoints;
layout(location=4) in vec4 aWeights;
uniform mat4 uViewProjection;
uniform mat4 uBones[64];
uniform bool uSkinned;
out vec3 vPosition;
out vec3 vNormal;
out vec3 vColor;
void main()
{
    mat4 skin=mat4(1.0);
    if(uSkinned) skin=uBones[aJoints.x]*aWeights.x+uBones[aJoints.y]*aWeights.y+
        uBones[aJoints.z]*aWeights.z+uBones[aJoints.w]*aWeights.w;
    vec4 p=skin*vec4(aPosition,1.0);
    vPosition=p.xyz;
    vNormal=mat3(skin)*aNormal;
    vColor=aColor.rgb;
    gl_Position=uViewProjection*p;
}
)GLSL";
const char* fragmentSource=R"GLSL(
in vec3 vPosition;
in vec3 vNormal;
in vec3 vColor;
layout(location=0) out vec4 outColor;
uniform vec3 uLight;
uniform float uExposure;
uniform float uHeight;
uniform bool uGround;
uniform bool uNormals;
vec3 toSrgb(vec3 v)
{
    v=max(v,vec3(0.0));
    return mix(12.92*v,1.055*pow(v,vec3(1.0/2.4))-0.055,step(vec3(0.0031308),v));
}
void main()
{
    vec3 n=normalize(vNormal);
    if(uNormals && !uGround) { outColor=vec4(n*0.5+0.5,1.0); return; }
    vec3 color=vColor;
    if(uGround)
    {
        vec2 p=vPosition.xz/max(uHeight*0.1,0.0001);
        vec2 width=max(fwidth(p),vec2(0.0001));
        vec2 edge=abs(fract(p-0.5)-0.5)/width;
        float grid=1.0-min(min(edge.x,edge.y),1.0);
        color=mix(color,color*0.65,grid*0.5);
    }
    float key=max(dot(n,uLight),0.0);
    float fill=max(dot(n,normalize(vec3(-uLight.x,0.25,-uLight.z))),0.0);
    float ambient=mix(0.12,0.34,n.y*0.5+0.5);
    vec3 radiance=color*(ambient+key*1.35+fill*0.18)*uExposure;
    // Soft shoulder avoids burning pale stone in the bright laboratory light.
    radiance=radiance/(vec3(1.0)+radiance*0.35);
    outColor=vec4(toSrgb(radiance),1.0);
}
)GLSL";
const char* lineVertex=R"GLSL(
layout(location=0) in vec3 aPosition;
uniform mat4 uViewProjection;
void main() { gl_Position=uViewProjection*vec4(aPosition,1.0); }
)GLSL";
const char* lineFragment=R"GLSL(
layout(location=0) out vec4 outColor;
void main() { outColor=vec4(0.12,0.95,0.9,1.0); }
)GLSL";
GLuint compile(GLenum type,const char* source,const char* defines,std::string& error)
{
    const GLuint shader=glCreateShader(type);
    if(!shader) { error="Impossible de creer un shader du colosse."; return 0; }
    const char* parts[]{"#version 450 core\n",defines,source};
    glShaderSource(shader,3,parts,nullptr); glCompileShader(shader);
    GLint success=0; glGetShaderiv(shader,GL_COMPILE_STATUS,&success);
    if(!success)
    {
        GLint length=0; glGetShaderiv(shader,GL_INFO_LOG_LENGTH,&length);
        std::vector<char> log(static_cast<std::size_t>((std::max)(length,1)),0);
        glGetShaderInfoLog(shader,length,nullptr,log.data());
        error="Shader de l'apercu du colosse : "+std::string(log.data());
        glDeleteShader(shader); return 0;
    }
    return shader;
}
GLuint program(const char* vs,const char* fs,const char* defines,std::string& error)
{
    const GLuint v=compile(GL_VERTEX_SHADER,vs,defines,error);
    if(!v) return 0;
    const GLuint f=compile(GL_FRAGMENT_SHADER,fs,defines,error);
    if(!f) { glDeleteShader(v); return 0; }
    GLuint p=glCreateProgram();
    if(p)
    {
        glAttachShader(p,v); glAttachShader(p,f); glLinkProgram(p);
        GLint success=0; glGetProgramiv(p,GL_LINK_STATUS,&success);
        if(!success)
        {
            GLint length=0; glGetProgramiv(p,GL_INFO_LOG_LENGTH,&length);
            std::vector<char> log(static_cast<std::size_t>((std::max)(length,1)),0);
            glGetProgramInfoLog(p,length,nullptr,log.data());
            error="Edition des liens de l'apercu du colosse : "+std::string(log.data());
            glDeleteProgram(p); p=0;
        }
    }
    else error="Impossible de creer le programme du colosse.";
    glDeleteShader(v); glDeleteShader(f); return p;
}

struct GpuMesh
{
    GLuint vao=0,vbo=0,ibo=0; GLsizei count=0;
    void clear()
    {
        if(vao) glDeleteVertexArrays(1,&vao);
        if(vbo) glDeleteBuffers(1,&vbo);
        if(ibo) glDeleteBuffers(1,&ibo);
        vao=vbo=ibo=0; count=0;
    }
    void draw() const
    { glBindVertexArray(vao); glDrawElements(GL_TRIANGLES,count,GL_UNSIGNED_INT,nullptr); }
    bool upload(const Mesh& mesh)
    {
        glCreateVertexArrays(1,&vao); glCreateBuffers(1,&vbo); glCreateBuffers(1,&ibo);
        const auto vb=static_cast<GLsizeiptr>(mesh.vertices.size()*sizeof(Vertex));
        const auto ib=static_cast<GLsizeiptr>(mesh.indices.size()*sizeof(std::uint32_t));
        glNamedBufferData(vbo,vb,mesh.vertices.data(),GL_STATIC_DRAW);
        glNamedBufferData(ibo,ib,mesh.indices.data(),GL_STATIC_DRAW);
        glVertexArrayVertexBuffer(vao,0,vbo,0,sizeof(Vertex));
        glVertexArrayElementBuffer(vao,ibo);
        const std::array<GLuint,5> offsets{{offsetof(Vertex,position),offsetof(Vertex,normal),
            offsetof(Vertex,color),offsetof(Vertex,joints),offsetof(Vertex,weights)}};
        const std::array<GLint,5> components{{3,3,4,4,4}};
        for(GLuint i=0;i<5;++i)
        {
            glEnableVertexArrayAttrib(vao,i);
            if(i==3) glVertexArrayAttribIFormat(vao,i,4,GL_UNSIGNED_SHORT,offsets[i]);
            else glVertexArrayAttribFormat(vao,i,components[i],GL_FLOAT,GL_FALSE,offsets[i]);
            glVertexArrayAttribBinding(vao,i,0);
        }
        count=static_cast<GLsizei>(mesh.indices.size());
        GLint64 allocatedVb=0,allocatedIb=0;
        glGetNamedBufferParameteri64v(vbo,GL_BUFFER_SIZE,&allocatedVb);
        glGetNamedBufferParameteri64v(ibo,GL_BUFFER_SIZE,&allocatedIb);
        return vao && vbo && ibo && allocatedVb==vb && allocatedIb==ib;
    }
};
struct Target
{
    GLuint fbo=0,color=0,depth=0;
    int width=0,height=0;
    void clear()
    {
        if(fbo) glDeleteFramebuffers(1,&fbo);
        if(color) glDeleteTextures(1,&color);
        if(depth) glDeleteTextures(1,&depth);
        fbo=color=depth=0; width=height=0;
    }
    bool resize(int w,int h)
    {
        if(width==w && height==h && fbo) return true;
        if(!fbo) glCreateFramebuffers(1,&fbo);
        if(!color) glCreateTextures(GL_TEXTURE_2D,1,&color);
        if(!depth) glCreateTextures(GL_TEXTURE_2D,1,&depth);
        // Keep the color handle stable across resizes: ImGui may already have
        // queued an image command referring to this texture in the same frame.
        for(GLuint id:{color,depth})
        {
            glBindTexture(GL_TEXTURE_2D,id);
            const bool z=id==depth;
            glTexImage2D(GL_TEXTURE_2D,0,z?GL_DEPTH_COMPONENT24:GL_RGBA8,w,h,0,
                z?GL_DEPTH_COMPONENT:GL_RGBA,z?GL_UNSIGNED_INT:GL_UNSIGNED_BYTE,nullptr);
            glTextureParameteri(id,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTextureParameteri(id,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTextureParameteri(id,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTextureParameteri(id,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        }
        glNamedFramebufferTexture(fbo,GL_COLOR_ATTACHMENT0,color,0);
        glNamedFramebufferTexture(fbo,GL_DEPTH_ATTACHMENT,depth,0);
        glNamedFramebufferDrawBuffer(fbo,GL_COLOR_ATTACHMENT0);
        glNamedFramebufferReadBuffer(fbo,GL_COLOR_ATTACHMENT0);
        if(!fbo || !color || !depth || glCheckNamedFramebufferStatus(fbo,GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
            return false;
        width=w; height=h; return true;
    }
};
}
struct StoneColossusPreview::Impl
{
    GLuint lit=0,lines=0,lineVao=0,lineVbo=0;
    std::array<GpuMesh,LodCount> meshes;
    GpuMesh ground;
    Target target;
    std::vector<int> parents;
    glm::vec3 centre{0};
    float radius=1,assetHeight=1;
    GLsizei lineCount=0;
    PreviewSettings previous;
    Pose previousPose;
    bool hasFrame=false;
    std::string error;
    void release()
    {
        for(auto& mesh:meshes) mesh.clear();
        ground.clear(); target.clear();
        if(lit) glDeleteProgram(lit);
        if(lines) glDeleteProgram(lines);
        if(lineVao) glDeleteVertexArrays(1,&lineVao);
        if(lineVbo) glDeleteBuffers(1,&lineVbo);
        lit=lines=lineVao=lineVbo=0; lineCount=0; hasFrame=false;
        parents.clear(); previousPose={};
    }
};
StoneColossusPreview::StoneColossusPreview():m(std::make_unique<Impl>()) {}
StoneColossusPreview::~StoneColossusPreview() { release(); }
void StoneColossusPreview::release() noexcept { m->release(); }
unsigned StoneColossusPreview::texture() const noexcept { return m->target.color; }
int StoneColossusPreview::width() const noexcept { return m->target.width; }
int StoneColossusPreview::height() const noexcept { return m->target.height; }
const std::string& StoneColossusPreview::error() const noexcept { return m->error; }
bool StoneColossusPreview::initialize()
{
    if(m->lit && m->lines) return true;
    State state; m->error.clear();
    GLuint lit=program(vertexSource,fragmentSource,"",m->error);
    GLuint lines=lit?program(lineVertex,lineFragment,"",m->error):0;
    if(!lit || !lines)
    { if(lit) glDeleteProgram(lit); if(lines) glDeleteProgram(lines); return false; }
    m->lit=lit; m->lines=lines;
    glCreateVertexArrays(1,&m->lineVao); glCreateBuffers(1,&m->lineVbo);
    glVertexArrayVertexBuffer(m->lineVao,0,m->lineVbo,0,sizeof(glm::vec3));
    glEnableVertexArrayAttrib(m->lineVao,0);
    glVertexArrayAttribFormat(m->lineVao,0,3,GL_FLOAT,GL_FALSE,0);
    glVertexArrayAttribBinding(m->lineVao,0,0);
    return true;
}
bool StoneColossusPreview::upload(const Colossus& asset)
{
    m->error.clear();
    if(asset.cancelled || asset.bones.empty() || asset.bones.size()>MaxPreviewBones || !validateRig(asset,m->error))
    { if(m->error.empty()) m->error="Squelette du colosse invalide."; return false; }
    for(const auto& mesh:asset.lods)
    {
        if(mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size()%3 ||
            mesh.vertices.size()>8000000 || mesh.indices.size()>24000000)
        { m->error="LOD du colosse vide ou trop volumineux."; return false; }
        for(auto index:mesh.indices) if(index>=mesh.vertices.size())
        { m->error="Indice hors du maillage du colosse."; return false; }
        for(const auto& v:mesh.vertices)
        {
            for(int i=0;i<3;++i) if(!finite(v.position[i]) || !finite(v.normal[i]) || !finite(v.color[i]))
            { m->error="Sommet du colosse invalide."; return false; }
            float total=0;
            for(int i=0;i<4;++i)
            {
                if(v.joints[i]>=asset.bones.size() || !finite(v.weights[i]) || v.weights[i]<0)
                { m->error="Influence de squelette invalide."; return false; }
                total+=v.weights[i];
            }
            if(std::abs(total-1)>0.002f || glm::dot(v.normal,v.normal)<1e-8f)
            { m->error="Poids ou normale du colosse invalides."; return false; }
        }
    }
    for(int i=0;i<3;++i) if(!finite(asset.boundsMin[i]) || !finite(asset.boundsMax[i]))
    { m->error="Dimensions du colosse invalides."; return false; }
    if(!initialize()) return false;
    State state; state.transfer();
    std::array<GpuMesh,LodCount> next;
    GpuMesh ground;
    bool ok=true;
    for(std::size_t i=0;i<LodCount;++i) if(!next[i].upload(asset.lods[i])) { ok=false; break; }
    const glm::vec3 centre=(asset.boundsMin+asset.boundsMax)*.5f;
    const float radius=(std::max)(glm::length(asset.boundsMax-asset.boundsMin)*.5f,0.01f);
    if(ok)
    {
        Mesh floor;
        const float extent=radius*3.f,y=asset.boundsMin.y-radius*.002f;
        for(const auto p:std::array<glm::vec3,4>{{{centre.x-extent,y,centre.z-extent},
            {centre.x-extent,y,centre.z+extent},{centre.x+extent,y,centre.z+extent},
            {centre.x+extent,y,centre.z-extent}}})
        { Vertex v; v.position=p; v.normal={0,1,0}; v.color={.13f,.145f,.16f,1}; floor.vertices.push_back(v); }
        floor.indices={0,1,2,0,2,3}; ok=ground.upload(floor);
    }
    if(!ok)
    {
        for(auto& mesh:next) mesh.clear();
        ground.clear();
        m->error="Allocation GPU impossible. L'ancien apercu est conserve."; return false;
    }
    for(auto& mesh:m->meshes) mesh.clear();
    m->ground.clear(); m->meshes=next; m->ground=ground;
    m->parents.clear(); for(const auto& bone:asset.bones) m->parents.push_back(bone.parent);
    m->centre=centre; m->radius=radius;
    m->assetHeight=(std::max)(asset.boundsMax.y-asset.boundsMin.y,0.001f);
    m->hasFrame=false; m->previousPose={};
    return true;
}
bool StoneColossusPreview::render(const PreviewSettings& input,const Pose& pose)
{
    if(!m->meshes[0].count) { m->error="Generez d'abord le colosse."; return false; }
    if(pose.palette.size()!=m->parents.size() || pose.global.size()!=m->parents.size() ||
        !validMatrices(pose.palette) || !validMatrices(pose.global))
    { m->error="Pose du colosse invalide."; return false; }
    const auto settings=sanitizeView(input);
    const bool samePose=equal(pose.palette,m->previousPose.palette) && equal(pose.global,m->previousPose.global);
    if(m->hasFrame && equal(settings,m->previous) && samePose) return true;
    State state; state.transfer(); state.draw(); m->error.clear();
    if(!m->target.resize(settings.width,settings.height))
    { m->error="Creation du framebuffer du colosse impossible."; m->hasFrame=false; return false; }
    if(!samePose || !m->hasFrame)
    {
        std::vector<glm::vec3> lines; lines.reserve(m->parents.size()*2);
        for(std::size_t i=0;i<m->parents.size();++i) if(m->parents[i]>=0)
        { lines.emplace_back(pose.global[m->parents[i]][3]); lines.emplace_back(pose.global[i][3]); }
        glNamedBufferData(m->lineVbo,static_cast<GLsizeiptr>(lines.size()*sizeof(glm::vec3)),lines.data(),GL_DYNAMIC_DRAW);
        m->lineCount=static_cast<GLsizei>(lines.size());
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,m->target.fbo);
    glViewport(0,0,settings.width,settings.height);
    float clear[]{srgb(settings.background.x),srgb(settings.background.y),srgb(settings.background.z),1};
    float depth=1;
    glClearNamedFramebufferfv(m->target.fbo,GL_COLOR,0,clear);
    glClearNamedFramebufferfv(m->target.fbo,GL_DEPTH,0,&depth);
    const glm::vec3 eye=m->centre+direction(settings.yaw,settings.pitch)*(settings.distance*m->radius);
    const glm::mat4 vp=glm::perspective(glm::radians(40.f),float(settings.width)/settings.height,
        m->radius*.01f,m->radius*(settings.distance+12.f))*glm::lookAt(eye,m->centre,glm::vec3(0,1,0));
    const glm::vec3 light=direction(settings.sunYaw,settings.sunElevation);
    const auto p=m->lit; glUseProgram(p);
    glUniformMatrix4fv(glGetUniformLocation(p,"uViewProjection"),1,GL_FALSE,glm::value_ptr(vp));
    glUniformMatrix4fv(glGetUniformLocation(p,"uBones[0]"),static_cast<GLsizei>(pose.palette.size()),GL_FALSE,glm::value_ptr(pose.palette[0]));
    glUniform3fv(glGetUniformLocation(p,"uLight"),1,glm::value_ptr(light));
    glUniform1f(glGetUniformLocation(p,"uExposure"),settings.exposure);
    glUniform1f(glGetUniformLocation(p,"uHeight"),m->assetHeight);
    glUniform1i(glGetUniformLocation(p,"uNormals"),settings.normals);
    if(settings.showGround)
    {
        glUniform1i(glGetUniformLocation(p,"uSkinned"),0);
        glUniform1i(glGetUniformLocation(p,"uGround"),1);
        m->ground.draw();
    }
    glUniform1i(glGetUniformLocation(p,"uSkinned"),1);
    glUniform1i(glGetUniformLocation(p,"uGround"),0);
    if(settings.wireframe) glPolygonMode(GL_FRONT_AND_BACK,GL_LINE);
    m->meshes[settings.lod].draw();
    if(settings.showBones && m->lineCount)
    {
        glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        glDisable(GL_DEPTH_TEST);
        glUseProgram(m->lines);
        glUniformMatrix4fv(glGetUniformLocation(m->lines,"uViewProjection"),1,GL_FALSE,glm::value_ptr(vp));
        glBindVertexArray(m->lineVao); glDrawArrays(GL_LINES,0,m->lineCount);
    }
    m->previous=settings; m->previousPose=pose; m->hasFrame=true;
    return true;
}
}
