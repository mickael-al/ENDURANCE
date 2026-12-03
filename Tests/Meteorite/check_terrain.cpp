#include "glcore.hpp"
#include "MeteorTerrainSampler.hpp"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>
using namespace EnduranceMeteor;
using ProceduralTerrain::MeshHandle;
namespace
{
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
void close(double a,double b,double tolerance,const char* message){require(std::abs(a-b)<=tolerance,message);}
void vertex(std::vector<std::uint32_t>& data,float x,float y,float z)
{
    auto q=[](float v){return std::uint32_t(std::lround(v*65534.0f/64.0f));};
    data.push_back(q(x)|(q(y)<<16));data.push_back(q(z));data.push_back(0);
}
void floor(std::vector<std::uint32_t>& data)
{
    vertex(data,0,10,0);vertex(data,64,10,0);vertex(data,0,10,64);
    vertex(data,64,10,0);vertex(data,64,10,64);vertex(data,0,10,64);
}
void wall(std::vector<std::uint32_t>& data)
{
    vertex(data,24,0,0);vertex(data,24,64,0);vertex(data,24,0,64);
    vertex(data,24,64,0);vertex(data,24,64,64);vertex(data,24,0,64);
}
MeshHandle mesh(unsigned first=0)
{
    MeshHandle value;value.slot=first/6;value.generation=1;value.firstVertex=first;
    value.vertexCount=6;value.extent=64;return value;
}
TerrainRayBatch finish(MeteorTerrainSampler& sampler,const std::vector<MeshHandle>& visible)
{
    TerrainRayBatch result;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(!sampler.poll(visible,result))
    {require(std::chrono::steady_clock::now()<deadline,"Meteor terrain fence timeout");std::this_thread::yield();}
    require(glGetError()==GL_NO_ERROR,"Meteor terrain GL error");return result;
}
}
extern "C" int meteor_terrain_tests(const char* shader)
{
    GLuint geometry=0,borrowed=0;
    try
    {
        glewExperimental=GL_TRUE;glewInit();while(glGetError()!=GL_NO_ERROR){}
        std::vector<std::uint32_t> data;floor(data);wall(data);
        glCreateBuffers(1,&geometry);glNamedBufferStorage(geometry,data.size()*4,data.data(),0);
        glCreateBuffers(1,&borrowed);glNamedBufferStorage(borrowed,1024,nullptr,0);
        for(GLuint i=0;i<3;++i)glBindBufferRange(GL_SHADER_STORAGE_BUFFER,i,borrowed,256,256);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER,geometry);
        MeteorTerrainSampler sampler;std::string error;
        require(!sampler.initialized()&&!sampler.busy(),"Sampler created resources before initialize");
        require(sampler.initialize(shader,error),error.c_str());
        const TerrainRay vertical{{8,50,8},{0,-1,0},100};
        const TerrainRay oblique{{8,50,8},{1,-1,0},100};
        std::vector<MeshHandle> visible{mesh(0),mesh(6)};
        require(sampler.submit(geometry,visible,{vertical,oblique,{{80,50,8},{0,-1,0},100},{{8,50,8},{0,1,0},100}},77),"Submit failed");
        require(!sampler.submit(geometry,visible,{vertical},78),"Allowed buffer reuse while busy");
        for(GLuint i=0;i<3;++i)
        {
            GLint binding=0;GLint64 start=0,size=0;
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&binding);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,i,&start);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,i,&size);
            require(GLuint(binding)==borrowed&&start==256&&size==256,"Ray probe leaked indexed GL state");
        }
        GLint generic=0;glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&generic);
        require(GLuint(generic)==geometry,"Ray probe leaked generic GL state");
        auto result=finish(sampler,visible);
        require(result.token==77&&result.hits.size()==4,"Batch identity");
        require(result.hits[0].available&&result.hits[1].available&&!result.hits[2].available&&!result.hits[3].available,"Ray availability");
        close(result.hits[0].position.y,10,.002,"Vertical floor height");
        close(result.hits[1].position.x,24,.002,"Oblique ray missed nearer wall");
        close(result.hits[1].position.y,34,.002,"Oblique ray contact height");
        require(result.hits[1].normal.x<-.99,"Normal does not oppose incoming ray");
        require(meteorSurfaceAvailable(visible,result.hits[1].position),"Cached contact lost coverage");
        require(!meteorSurfaceAvailable({},result.hits[1].position),"Unloaded contact retained coverage");

        require(sampler.submit(geometry,visible,{oblique},80),"Unload submit");
        result=finish(sampler,{visible.front()});
        require(!result.hits[0].available&&result.hits[0].stale,"Removed nearest wall became farther floor");
        require(sampler.submit(geometry,{visible.front()},{oblique},81),"Insertion submit");
        result=finish(sampler,visible);
        require(!result.hits[0].available&&result.hits[0].stale,"New nearer mesh ignored");
        require(sampler.submit(geometry,visible,{oblique},82),"Replacement submit");
        auto changed=visible;changed[1].generation++;
        result=finish(sampler,changed);
        require(!result.hits[0].available&&result.hits[0].stale,"Changed allocation accepted stale data");
        require(sampler.submit(geometry,visible,{oblique},83),"Unrelated change submit");
        changed=visible;auto unrelated=mesh();unrelated.baseChunkCoordinate[0]=10;changed.push_back(unrelated);
        result=finish(sampler,changed);
        require(result.hits[0].available&&!result.hits[0].stale,"Unrelated publication invalidated whole event");

        visible={mesh()};visible.front().baseChunkCoordinate={16777216,-1000,-16777216};
        const double far=1073741824.;
        const TerrainRay distant{{far+8,-54000,-far+8},{0,-1,0},12000};
        require(sampler.submit(geometry,visible,{distant},90),"Distant submit");
        result=finish(sampler,visible);
        require(result.hits[0].available,"Far world missed");
        close(result.hits[0].position.x,far+8,1e-8,"Far X precision");
        close(result.hits[0].position.y,-63990,.002,"Clipped far ray precision");
        visible={mesh()};
        require(sampler.submit(geometry,visible,{vertical},100),"Cancel submit");sampler.cancel();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while(sampler.busy())
        {require(!sampler.poll(visible,result),"Cancelled result delivered");require(std::chrono::steady_clock::now()<deadline,"Cancel timeout");std::this_thread::yield();}
        require(sampler.submit(geometry,visible,{vertical},101),"Restart submit");sampler.cancel();
        while(!sampler.submit(geometry,visible,{vertical},102))
        {require(std::chrono::steady_clock::now()<deadline,"Abandoned query blocks new event");std::this_thread::yield();}
        result=finish(sampler,visible);require(result.token==102&&result.hits[0].available,"Abandoned query leaked");
        visible[0].vertexCount=6000003;
        require(sampler.submit(geometry,visible,{vertical},110),"Budget submit");
        result=finish(sampler,visible);require(result.budgetLimited&&!result.hits[0].available,"Partial overbudget ray returned hit");
        require(!sampler.submit(geometry,visible,{{{8,50,8},{0,0,0},100}},111),"Zero direction accepted");
        require(!sampler.submit(geometry,visible,{{{std::numeric_limits<double>::quiet_NaN(),50,8},{0,-1,0},100}},112),"NaN accepted");
        require(!sampler.submit(geometry,visible,std::vector<TerrainRay>(9),113),"Unbounded ray batch accepted");
        sampler.shutdown();require(!sampler.initialized()&&!sampler.busy(),"Shutdown retains resources");
        glDeleteBuffers(1,&geometry);glDeleteBuffers(1,&borrowed);
        std::cout<<"Meteor resident rays: oblique nearest obstacle, precise coordinates, publication validation, cancellation, budgets and GL state OK\n";
        return 0;
    }
    catch(const std::exception& e)
    {
        std::cerr<<e.what()<<'\n';if(geometry)glDeleteBuffers(1,&geometry);if(borrowed)glDeleteBuffers(1,&borrowed);return 1;
    }
}
