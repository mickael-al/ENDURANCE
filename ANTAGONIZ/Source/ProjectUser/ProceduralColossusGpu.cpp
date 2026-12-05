#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ProceduralColossusGpu.hpp"
#include "ColossusMarchingCubesTables.hpp"
#include "glcore.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace EnduranceColossus
{
namespace
{
constexpr std::uint64_t MaxRawVertices=24000000; // 480 MB across the three CPU readbacks.
constexpr std::uint64_t OutputPageBytes=32ull*1024*1024;
constexpr unsigned CountGroupsPerDispatch=16384;
constexpr unsigned DensitySlicesPerDispatch=4;

// All state touched by compute is local to this authoring operation. In
// particular, restore indexed ranges, not just SSBO names, for engine callers.
struct ComputeState
{
    GLint program=0,activeTexture=0,texture3D=0,texture2D=0,genericStorage=0;
    GLint samplers[2]{};
    struct Buffer { GLint name=0;GLint64 start=0,size=0; } buffers[4];
    struct Image { GLint name=0,level=0,layered=0,layer=0,access=0,format=0; } image;
    ComputeState()
    {
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_ACTIVE_TEXTURE,&activeTexture);
        glActiveTexture(GL_TEXTURE0);glGetIntegerv(GL_TEXTURE_BINDING_3D,&texture3D);
        glActiveTexture(GL_TEXTURE1);glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture2D);
        glActiveTexture(activeTexture);
        for(unsigned i=0;i<2;++i) glGetIntegeri_v(GL_SAMPLER_BINDING,i,&samplers[i]);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&genericStorage);
        for(unsigned i=0;i<4;++i)
        {
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&buffers[i].name);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,i,&buffers[i].start);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,i,&buffers[i].size);
        }
        glGetIntegeri_v(GL_IMAGE_BINDING_NAME,0,&image.name);glGetIntegeri_v(GL_IMAGE_BINDING_LEVEL,0,&image.level);
        glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED,0,&image.layered);glGetIntegeri_v(GL_IMAGE_BINDING_LAYER,0,&image.layer);
        glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS,0,&image.access);glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT,0,&image.format);
    }
    ~ComputeState()
    {
        glUseProgram(program);
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_3D,texture3D);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,texture2D);
        glActiveTexture(activeTexture);
        for(unsigned i=0;i<2;++i) glBindSampler(i,samplers[i]);
        for(unsigned i=0;i<4;++i)
        {
            const auto& b=buffers[i];
            if(b.name && b.size>0) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,i,b.name,b.start,b.size);
            else glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,b.name);
        }
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,genericStorage);
        glBindImageTexture(0,image.name,image.level,GLboolean(image.layered),image.layer,image.access,image.format);
    }
};
void require(bool condition,const char* message)
{ if(!condition) throw std::runtime_error(message); }
void checkGl(const char* operation)
{
    const GLenum code=glGetError();
    if(code!=GL_NO_ERROR) throw std::runtime_error(std::string(operation)+" (OpenGL "+std::to_string(code)+")");
}
std::string readShader(const std::filesystem::path& path,unsigned depth=0)
{
    require(depth<16,"Shader include depth exceeded.");
    std::ifstream input(path);
    if(!input) throw std::runtime_error("Cannot read colossus shader: "+path.string());
    std::ostringstream result;std::string line;
    while(std::getline(input,line))
    {
        const auto first=line.find_first_not_of(" \t");
        if(first!=std::string::npos && line.compare(first,8,"#include")==0)
        {
            const auto a=line.find('"',first+8),b=a==std::string::npos?a:line.find('"',a+1);
            require(a!=std::string::npos && b!=std::string::npos,"Invalid colossus shader include.");
            result<<readShader(path.parent_path()/line.substr(a+1,b-a-1),depth+1)<<'\n';
        }
        else result<<line<<'\n';
    }
    return result.str();
}
GLuint compile(const std::filesystem::path& path,const char* defines="")
{
    auto source=readShader(path);
    const auto versionEnd=source.find('\n');
    require(versionEnd!=std::string::npos,"Missing shader version.");
    source.insert(versionEnd+1,defines);
    const GLuint shader=glCreateShader(GL_COMPUTE_SHADER);
    require(shader!=0,"Cannot create colossus compute shader.");
    const char* text=source.c_str();glShaderSource(shader,1,&text,nullptr);glCompileShader(shader);
    GLint success=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&success);
    if(!success)
    {
        GLint length=0;glGetShaderiv(shader,GL_INFO_LOG_LENGTH,&length);
        std::string log(std::max(length,1), '\0');glGetShaderInfoLog(shader,length,nullptr,&log[0]);
        glDeleteShader(shader);throw std::runtime_error(path.filename().string()+": "+log);
    }
    const GLuint program=glCreateProgram();glAttachShader(program,shader);glLinkProgram(program);glDeleteShader(shader);
    glGetProgramiv(program,GL_LINK_STATUS,&success);
    if(!success)
    {
        GLint length=0;glGetProgramiv(program,GL_INFO_LOG_LENGTH,&length);
        std::string log(std::max(length,1),'\0');glGetProgramInfoLog(program,length,nullptr,&log[0]);
        glDeleteProgram(program);throw std::runtime_error(path.filename().string()+": "+log);
    }
    return program;
}
void scalar(GLuint program,const char* name,float value)
{ glUniform1f(glGetUniformLocation(program,name),value); }
void integer(GLuint program,const char* name,unsigned value)
{ glUniform1ui(glGetUniformLocation(program,name),value); }
void bounds(GLuint program,const Layout& layout)
{
    glUniform3fv(glGetUniformLocation(program,"uBoundsMin"),1,&layout.boundsMin.x);
    glUniform3fv(glGetUniformLocation(program,"uBoundsMax"),1,&layout.boundsMax.x);
}
}
struct ColossusGpuGenerator::Impl
{
    enum class Stage { Idle,Columns,Density,Counting,Emitting } stage=Stage::Idle;
    GLuint programs[4]{}; // columns, density, count, emit
    std::filesystem::path programDirectory;
    GLuint density=0,columns=0,tables=0,metadata=0,output=0,overflow=0,queries[2]{};
    GLsync fence=nullptr;
    GpuSurface result;
    std::vector<std::uint32_t> offsets;
    bool available=false,cancelRequested=false;
    std::string status,error;
    float progress=0;
    unsigned z=0,pendingZ=0,lod=0,groupCursor=0,pendingGroups=0;
    unsigned groupsX=0,groupsY=0,groupsZ=0,groupCount=0;
    std::uint32_t pendingFirst=0,pendingVertices=0;
    std::uint64_t rawVertices=0,maximumBlock=0,outputCapacity=0,metadataBytes=0;
    unsigned maximumDispatchX=0;
    std::chrono::steady_clock::time_point started;

    void clearWork() noexcept
    {
        if(fence) glDeleteSync(fence);
        fence=nullptr;
        if(density) glDeleteTextures(1,&density);
        if(columns) glDeleteTextures(1,&columns);
        const GLuint buffers[]{tables,metadata,output,overflow};
        if(tables || metadata || output || overflow) glDeleteBuffers(4,buffers);
        if(queries[0] || queries[1]) glDeleteQueries(2,queries);
        density=columns=tables=metadata=output=overflow=0;queries[0]=queries[1]=0;
        std::vector<std::uint32_t>().swap(offsets);metadataBytes=outputCapacity=0;
    }
    void stopWithError(const std::string& message)
    {
        clearWork();stage=Stage::Idle;available=false;result={};
        error=message;status="Echec de la generation GPU.";
    }
    void updateMemory()
    {
        const auto n=std::uint64_t(result.params.resolution);
        const auto bytes=n*n*n*4+n*n*16+sizeof(MarchingCubes::PackedTables)+metadataBytes+
            outputCapacity*sizeof(SurfaceVertex)+4;
        result.statistics.peakGpuBytes=std::max(result.statistics.peakGpuBytes,bytes);
    }
    void bindDensity()
    {
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_3D,density);glBindSampler(0,0);
    }
    void dispatch(GLuint program,unsigned x,unsigned y=1,unsigned depth=1)
    {
        glUseProgram(program);glQueryCounter(queries[0],GL_TIMESTAMP);
        glDispatchCompute(x,y,depth);
        glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT|GL_TEXTURE_FETCH_BARRIER_BIT|
                        GL_SHADER_STORAGE_BARRIER_BIT|GL_BUFFER_UPDATE_BARRIER_BIT);
        glQueryCounter(queries[1],GL_TIMESTAMP);
        fence=glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE,0);
        require(fence!=nullptr,"Cannot fence colossus GPU work.");glFlush();
        checkGl("Dispatching colossus GPU generation");
    }
    bool completed()
    {
        if(!fence) return true;
        const auto state=glClientWaitSync(fence,0,0);
        if(state==GL_TIMEOUT_EXPIRED) return false;
        require(state!=GL_WAIT_FAILED,"Colossus GPU fence failed.");
        GLuint64 begin=0,end=0;
        glGetQueryObjectui64v(queries[0],GL_QUERY_RESULT,&begin);glGetQueryObjectui64v(queries[1],GL_QUERY_RESULT,&end);
        if(end>=begin) result.statistics.gpuMilliseconds+=double(end-begin)/1000000.0;
        glDeleteSync(fence);fence=nullptr;return true;
    }
    void fieldUniforms(GLuint program)
    {
        const auto& p=result.params;const auto& layout=result.layout;
        glUseProgram(program);integer(program,"uResolution",p.resolution);integer(program,"uSeed",p.seed);bounds(program,layout);
        scalar(program,"uBaseRadius",p.baseRadius);scalar(program,"uMountainHeight",p.mountainHeight);
        scalar(program,"uBaseThickness",p.baseThickness);scalar(program,"uLegHeight",p.legHeight);
        scalar(program,"uLegThickness",p.legThickness);scalar(program,"uLegInset",p.legInset);
        scalar(program,"uLegSplay",p.legSplay);scalar(program,"uStrataScale",p.strataScale);
        scalar(program,"uFractureStrength",p.fractureStrength);scalar(program,"uErosionStrength",p.erosionStrength);
        scalar(program,"uDetailStrength",p.detailStrength);
        const auto step=(layout.boundsMax-layout.boundsMin)/float(p.resolution-1);
        scalar(program,"uVoxelSize",std::max(step.x,std::max(step.y,step.z)));
        glUniform1i(glGetUniformLocation(program,"uNoiseOctaves"),p.noiseOctaves);
        for(unsigned anchor=0;anchor<4;++anchor)
        {
            std::array<float,LegCount*3> points{};
            for(std::size_t leg=0;leg<LegCount;++leg)
            {
                const auto& l=layout.legs[leg];
                const auto& v=anchor==0?l.hip:anchor==1?l.knee:anchor==2?l.ankle:l.sole;
                for(unsigned axis=0;axis<3;++axis) points[leg*3+axis]=v[axis];
            }
            const char* names[]{"uLegHip[0]","uLegKnee[0]","uLegAnkle[0]","uLegSole[0]"};
            glUniform3fv(glGetUniformLocation(program,names[anchor]),GLsizei(LegCount),points.data());
        }
    }
    void generateDensity()
    {
        stage=Stage::Density;
        const auto n=unsigned(result.params.resolution);
        pendingZ=std::min(DensitySlicesPerDispatch,n-z);
        glUseProgram(programs[1]);integer(programs[1],"uZStart",z);integer(programs[1],"uZCount",pendingZ);
        glActiveTexture(GL_TEXTURE1);glBindTexture(GL_TEXTURE_2D,columns);glBindSampler(1,0);
        glBindImageTexture(0,density,0,GL_TRUE,0,GL_WRITE_ONLY,GL_R32F);
        status="Champ GPU "+std::to_string(n)+" x "+std::to_string(n)+" x "+std::to_string(n)+
            " : tranche "+std::to_string(z+pendingZ)+" / "+std::to_string(n);
        progress=.02f+.53f*float(z)/float(n);
        dispatch(programs[1],(n+7)/8,(n+7)/8,pendingZ);
    }
    void meshUniforms(GLuint program)
    {
        glUseProgram(program);
        integer(program,"uResolution",result.lods[lod].resolution);
        integer(program,"uFieldResolution",result.params.resolution);
        glUniform3ui(glGetUniformLocation(program,"uGroupDimensions"),groupsX,groupsY,groupsZ);
        bounds(program,result.layout);
    }
    void startLod()
    {
        const unsigned n=unsigned(result.params.resolution)>>lod;
        auto& current=result.lods[lod];current.resolution=int(n);
        result.statistics.resolutions[lod]=int(n);
        groupsX=(n-1+7)/8;groupsY=(n-1+3)/4;groupsZ=(n-1+3)/4;
        groupCount=groupsX*groupsY*groupsZ;groupCursor=0;
        metadataBytes=(std::uint64_t(groupCount)+1)*sizeof(std::uint32_t);
        require(metadataBytes<=maximumBlock,"Colossus group counts exceed the GPU storage-block limit.");
        if(!metadata) glCreateBuffers(1,&metadata);
        glNamedBufferData(metadata,GLsizeiptr(metadataBytes),nullptr,GL_DYNAMIC_COPY);
        checkGl("Allocating colossus group metadata");updateMemory();
        meshUniforms(programs[2]);meshUniforms(programs[3]);stage=Stage::Counting;
        countNext();
    }
    void bindMesh()
    {
        bindDensity();glBindBufferBase(GL_SHADER_STORAGE_BUFFER,0,tables);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,1,metadata);
    }
    void countNext()
    {
        pendingGroups=std::min(CountGroupsPerDispatch,groupCount-groupCursor);
        pendingGroups=std::min(pendingGroups,maximumDispatchX);
        glUseProgram(programs[2]);integer(programs[2],"uGroupFirst",groupCursor);
        integer(programs[2],"uGroupCount",pendingGroups);bindMesh();
        status="LOD "+std::to_string(lod)+" : comptage marching cubes";
        progress=.55f+.15f*float(lod)+.04f*float(groupCursor)/float(groupCount);
        dispatch(programs[2],pendingGroups);
    }
    void prepareEmission()
    {
        offsets.resize(std::size_t(groupCount)+1);
        glGetNamedBufferSubData(metadata,0,GLsizeiptr(std::uint64_t(groupCount)*4),offsets.data());
        result.statistics.readbackBytes+=std::uint64_t(groupCount)*4;
        std::uint64_t total=0;
        for(unsigned i=0;i<groupCount;++i)
        {
            const auto count=offsets[i];
            require(count<=128*15 && count%3==0,"Invalid GPU marching-cubes group count.");
            offsets[i]=std::uint32_t(total);total+=count;
            require(total<=MaxRawVertices && rawVertices+total<=MaxRawVertices,
                "Colossus surface exceeds the 24-million-vertex readback budget; reduce detail or resolution.");
        }
        offsets[groupCount]=std::uint32_t(total);
        require(total>0,"Colossus GPU field produced an empty surface.");
        result.lods[lod].vertices.resize(std::size_t(total));rawVertices+=total;
        result.statistics.triangles[lod]=std::uint32_t(total/3);
        glNamedBufferSubData(metadata,0,GLsizeiptr(metadataBytes),offsets.data());
        if(!output)
        {
            outputCapacity=std::min(OutputPageBytes,maximumBlock)/sizeof(SurfaceVertex);
            // Every group fits even on the minimum supported storage-block size.
            require(outputCapacity>=128*15,"GPU storage-block limit is too small for marching cubes.");
            glCreateBuffers(1,&output);glNamedBufferData(output,GLsizeiptr(outputCapacity*sizeof(SurfaceVertex)),nullptr,GL_STREAM_READ);
            glCreateBuffers(1,&overflow);const std::uint32_t zero=0;
            glNamedBufferData(overflow,sizeof(zero),&zero,GL_DYNAMIC_READ);
            checkGl("Allocating paged colossus surface output");updateMemory();
        }
        groupCursor=0;stage=Stage::Emitting;emitNext();
    }
    void emitNext()
    {
        while(groupCursor<groupCount && offsets[groupCursor]==offsets[groupCursor+1]) ++groupCursor;
        if(groupCursor==groupCount) { finishLod();return; }
        pendingFirst=offsets[groupCursor];
        unsigned end=groupCursor;
        const unsigned dispatchLimit=std::min(CountGroupsPerDispatch,maximumDispatchX);
        while(end<groupCount && end-groupCursor<dispatchLimit &&
            std::uint64_t(offsets[end+1])-pendingFirst<=outputCapacity) ++end;
        require(end>groupCursor,"A marching-cubes group exceeds the output page.");
        pendingGroups=end-groupCursor;pendingVertices=offsets[end]-pendingFirst;
        const std::uint32_t zero=0;glNamedBufferSubData(overflow,0,sizeof(zero),&zero);
        glUseProgram(programs[3]);integer(programs[3],"uGroupFirst",groupCursor);
        integer(programs[3],"uGroupCount",pendingGroups);integer(programs[3],"uOutputFirst",pendingFirst);
        integer(programs[3],"uVertexCapacity",pendingVertices);bindMesh();
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER,2,output);glBindBufferBase(GL_SHADER_STORAGE_BUFFER,3,overflow);
        status="LOD "+std::to_string(lod)+" : extraction GPU et lecture par pages";
        progress=.55f+.15f*float(lod)+.04f+.11f*float(groupCursor)/float(groupCount);
        dispatch(programs[3],pendingGroups);
    }
    void readPage()
    {
        std::uint32_t exceeded=0;glGetNamedBufferSubData(overflow,0,sizeof(exceeded),&exceeded);
        require(exceeded==0,"Colossus GPU output overflow; no partial mesh was published.");
        require(std::uint64_t(pendingFirst)+pendingVertices<=result.lods[lod].vertices.size(),"Invalid colossus readback range.");
        const auto bytes=std::uint64_t(pendingVertices)*sizeof(SurfaceVertex);
        glGetNamedBufferSubData(output,0,GLsizeiptr(bytes),result.lods[lod].vertices.data()+pendingFirst);
        checkGl("Reading colossus surface page");result.statistics.readbackBytes+=bytes+sizeof(exceeded);
        groupCursor+=pendingGroups;emitNext();
    }
    void finishLod()
    {
        if(++lod<LodCount) { startLod();return; }
        result.statistics.generationMilliseconds=std::chrono::duration<double,std::milli>(
            std::chrono::steady_clock::now()-started).count();
        clearWork();stage=Stage::Idle;available=true;progress=1;error.clear();
        status="Trois LOD generes sur GPU ; preparation du rig disponible.";
    }
};

ColossusGpuGenerator::ColossusGpuGenerator():m(std::make_unique<Impl>()) {}
ColossusGpuGenerator::~ColossusGpuGenerator() { release(); }
bool ColossusGpuGenerator::busy() const noexcept { return m->stage!=Impl::Stage::Idle; }
bool ColossusGpuGenerator::ready() const noexcept { return m->available; }
float ColossusGpuGenerator::progress() const noexcept { return m->progress; }
const std::string& ColossusGpuGenerator::status() const noexcept { return m->status; }
const std::string& ColossusGpuGenerator::error() const noexcept { return m->error; }
void ColossusGpuGenerator::cancel() { if(busy()) m->cancelRequested=true; }
bool ColossusGpuGenerator::takeResult(GpuSurface& result)
{
    if(!m->available) return false;
    result=std::move(m->result);m->result={};m->available=false;return true;
}
void ColossusGpuGenerator::release() noexcept
{
    m->clearWork();
    for(auto& program:m->programs) { if(program) glDeleteProgram(program);program=0; }
    m->programDirectory.clear();m->stage=Impl::Stage::Idle;m->available=false;m->result={};
}
bool ColossusGpuGenerator::start(const Params& parameters,const std::string& directory)
{
    if(busy()) { m->error="A colossus GPU job is already running.";return false; }
    if(glGetString(GL_VERSION)==nullptr)
    { m->error="Colossus generation requires a current OpenGL context.";return false; }
    GLint major=0,minor=0;
    glGetIntegerv(GL_MAJOR_VERSION,&major);glGetIntegerv(GL_MINOR_VERSION,&minor);
    if(major<4 || (major==4 && minor<5))
    { m->error="Colossus generation requires OpenGL 4.5 or newer.";return false; }
    if(!glCreateTextures || !glGetTextureImage || !glDispatchCompute || !glGetNamedBufferSubData)
    { m->error="Colossus generation requires OpenGL 4.5 compute and direct-state access.";return false; }
    ComputeState guard;
    try
    {
        m->clearWork();m->result={};m->available=false;m->cancelRequested=false;m->error.clear();m->progress=0;
        const auto params=sanitize(parameters);m->result.params=params;m->result.layout=makeLayout(params);
        const auto n=unsigned(params.resolution);
        GLint maximumTexture=0,maximumDispatch=0;GLint64 maximumBlock=0;
        glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE,&maximumTexture);
        glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE,&maximumBlock);
        glGetIntegeri_v(GL_MAX_COMPUTE_WORK_GROUP_COUNT,0,&maximumDispatch);
        require(n<=unsigned(maximumTexture),"Requested colossus grid exceeds the GPU 3D-texture limit.");
        require(maximumBlock>=1024*1024 && maximumDispatch>0,"Insufficient compute storage limits.");
        m->maximumBlock=std::uint64_t(maximumBlock);m->maximumDispatchX=unsigned(maximumDispatch);
        const auto path=std::filesystem::absolute(std::filesystem::u8path(directory)).lexically_normal();
        if(path!=m->programDirectory || !m->programs[0] || !m->programs[1] || !m->programs[2] || !m->programs[3])
        {
            for(auto& program:m->programs) { if(program) glDeleteProgram(program);program=0; }
            m->programs[0]=compile(path/"columns.C.glsl");m->programs[1]=compile(path/"density.C.glsl");
            m->programs[2]=compile(path/"meshing.C.glsl","#define EMIT_PASS 0\n");
            m->programs[3]=compile(path/"meshing.C.glsl","#define EMIT_PASS 1\n");m->programDirectory=path;
        }
        glCreateTextures(GL_TEXTURE_3D,1,&m->density);
        glTextureStorage3D(m->density,1,GL_R32F,GLsizei(n),GLsizei(n),GLsizei(n));
        glTextureParameteri(m->density,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTextureParameteri(m->density,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTextureParameteri(m->density,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTextureParameteri(m->density,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        glTextureParameteri(m->density,GL_TEXTURE_WRAP_R,GL_CLAMP_TO_EDGE);
        glCreateTextures(GL_TEXTURE_2D,1,&m->columns);glTextureStorage2D(m->columns,1,GL_RGBA32F,GLsizei(n),GLsizei(n));
        glTextureParameteri(m->columns,GL_TEXTURE_MIN_FILTER,GL_NEAREST);glTextureParameteri(m->columns,GL_TEXTURE_MAG_FILTER,GL_NEAREST);
        checkGl("Allocating complete colossus GPU field");
        const auto packed=MarchingCubes::makePackedTables();glCreateBuffers(1,&m->tables);
        glNamedBufferData(m->tables,sizeof(packed),packed.data(),GL_STATIC_DRAW);glGenQueries(2,m->queries);
        m->rawVertices=0;m->lod=0;m->z=0;m->metadataBytes=m->outputCapacity=0;
        m->result.statistics.densitySamples=std::uint64_t(n)*n*n;m->updateMemory();
        m->fieldUniforms(m->programs[0]);m->fieldUniforms(m->programs[1]);
        m->started=std::chrono::steady_clock::now();m->stage=Impl::Stage::Columns;
        m->status="GPU : relief multi-octave de la montagne";
        glBindImageTexture(0,m->columns,0,GL_FALSE,0,GL_WRITE_ONLY,GL_RGBA32F);
        m->dispatch(m->programs[0],(n+7)/8,(n+7)/8);return true;
    }
    catch(const std::exception& exception) { m->stopWithError(exception.what());return false; }
}
void ColossusGpuGenerator::tick()
{
    if(!busy()) return;
    ComputeState guard;
    try
    {
        if(!m->completed()) return;
        if(m->cancelRequested)
        {
            m->clearWork();m->stage=Impl::Stage::Idle;m->available=false;m->result={};
            m->status="Generation GPU annulee.";return;
        }
        switch(m->stage)
        {
        case Impl::Stage::Columns: m->generateDensity();break;
        case Impl::Stage::Density:
            m->z+=m->pendingZ;
            if(m->z<unsigned(m->result.params.resolution)) m->generateDensity();else m->startLod();
            break;
        case Impl::Stage::Counting:
            m->groupCursor+=m->pendingGroups;
            if(m->groupCursor<m->groupCount) m->countNext();else m->prepareEmission();
            break;
        case Impl::Stage::Emitting: m->readPage();break;
        default: break;
        }
    }
    catch(const std::exception& exception) { m->stopWithError(exception.what()); }
}
}
