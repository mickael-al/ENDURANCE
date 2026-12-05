#include "ProceduralColossus.hpp"
#include "ProceduralColossusRig.hpp"
#include "ProceduralColossusExport.hpp"
#include "ColossusEngineBridge.hpp"
#include "glcore.hpp"
#include "gpu_test_helpers.hpp"
#include "hv/cpputil/json.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#include "preview_capture.hpp"

namespace C=EnduranceColossus;
using Json=nlohmann::json;
namespace
{
void require(bool ok,const std::string& message)
{ if(!ok) throw std::runtime_error(message); }
bool finite(float v)
{ std::uint32_t bits; std::memcpy(&bits,&v,4); return (bits&0x7f800000u)!=0x7f800000u; }
bool near(glm::vec3 a,glm::vec3 b,float tolerance=2e-5f)
{ return glm::length(a-b)<tolerance; }
bool near(const glm::mat4& a,const glm::mat4& b,float tolerance=2e-5f)
{
    for(int col=0;col<4;++col) for(int row=0;row<4;++row)
        if(std::abs(a[col][row]-b[col][row])>tolerance) return false;
    return true;
}
glm::vec3 skinned(const C::Vertex& v,const C::Pose& pose)
{
    glm::vec4 value(0);
    for(int i=0;i<4;++i) value+=v.weights[i]*(pose.palette.at(v.joints[i])*glm::vec4(v.position,1));
    return glm::vec3(value);
}
#include "underside_geometry_checks.hpp"
void checkAsset(const C::Colossus& asset)
{
    std::string error; require(C::validateRig(asset,error),"Rig: "+error);
    require(asset.bones.size()==20 && asset.legs.size()==6,"Unexpected rig size");
    C::Pose rest; require(C::restPose(asset,rest),"Cannot evaluate rest pose");
    std::array<glm::vec3,C::LegCount> soles{};
    for(std::size_t leg=0;leg<asset.legs.size();++leg)
        soles[leg]=glm::vec3(rest.global[asset.legs[leg].joints[2]]*glm::vec4(asset.legs[leg].footOffset,1));
    const float radius=glm::length(glm::vec2(soles[0].x,soles[0].z))/(1.0f+asset.params.legSplay);
    const float rigidSoleTop=rest.global[asset.legs[0].joints[2]][3].y-radius*.016f;
    require(std::abs((asset.boundsMax.y-asset.boundsMin.y)-asset.params.height)<1e-4f,"Incorrect target height");
    require(std::abs(asset.boundsMin.y)<1e-4f,"Soles are not on y=0");
    require(asset.statistics.densitySamples==std::uint64_t(asset.params.resolution)*asset.params.resolution*asset.params.resolution,
        "Generation did not retain the requested full-volume sample count");
    require(asset.statistics.peakGpuBytes>=asset.statistics.densitySamples*sizeof(float),
        "GPU statistics omit the full density allocation");
    for(const auto& leg:asset.legs)
    {
        const auto foot=leg.joints[2];
        const auto sole=glm::vec3(rest.global[foot]*glm::vec4(leg.footOffset,1));
        unsigned footVertices=0;
        for(const auto& vertex:asset.lods[0].vertices)
        {
            float weight=0;
            for(int i=0;i<4;++i) if(vertex.joints[i]==foot) weight+=vertex.weights[i];
            if(weight>.25f && glm::length(vertex.position-sole)<asset.params.height*.15f) ++footVertices;
        }
        require(footVertices>8,"A leg has no actual weighted foot geometry near its sole");
    }
    std::set<std::string> names;
    for(std::size_t i=0;i<asset.bones.size();++i)
    {
        require(names.insert(asset.bones[i].name).second,"Duplicate bone name");
        require(asset.bones[i].parent<int(i),"Invalid parent order");
        require(near(rest.global[i]*asset.bones[i].inverseBind,glm::mat4(1)),"Inverse bind mismatch");
        require(near(rest.palette[i],glm::mat4(1)),"Rest skin palette is not identity");
    }
    for(std::size_t lod=0;lod<C::LodCount;++lod)
    {
        const auto& mesh=asset.lods[lod];
        require(!mesh.vertices.empty() && mesh.indices.size()%3==0,"Invalid mesh");
        if(lod) require(mesh.indices.size()<asset.lods[lod-1].indices.size(),"LOD does not reduce geometry");
        std::unordered_map<std::uint64_t,unsigned> edges;
        std::array<unsigned,C::LegCount> soleVertices{};
        std::array<float,C::LegCount> lowestSole;
        lowestSole.fill(std::numeric_limits<float>::max());
        double orientedArea=0,totalArea=0;
        for(const auto& v:mesh.vertices)
        {
            float sum=0;
            for(int i=0;i<3;++i) require(finite(v.position[i]) && finite(v.normal[i]),"Nonfinite vertex");
            require(std::abs(glm::length(v.normal)-1)<1e-3f,"Nonunit normal");
            for(int i=0;i<4;++i)
            {
                require(v.joints[i]<asset.bones.size(),"Invalid joint index");
                require(finite(v.weights[i]) && v.weights[i]>=0,"Invalid skin weight");
                sum+=v.weights[i];
            }
            require(std::abs(sum-1)<2e-5f,"Weights do not sum to one");
            require(near(skinned(v,rest),v.position),"Rest skinning moves a vertex");
            // Check the whole lower foot, including the raised cavity interior,
            // rather than only the lowest supporting ring. Every vertex below
            // the ankle blend must remain rigidly attached to its own foot.
            if(v.position.y<=rigidSoleTop)
            {
                std::size_t nearest=0;
                for(std::size_t leg=1;leg<soles.size();++leg)
                {
                    const auto candidate=v.position-soles[leg],current=v.position-soles[nearest];
                    if(glm::dot(candidate,candidate)<glm::dot(current,current)) nearest=leg;
                }
                float footWeight=0;
                for(int influence=0;influence<4;++influence)
                    if(v.joints[influence]==asset.legs[nearest].joints[2]) footWeight+=v.weights[influence];
                require(footWeight>.99999f,"LOD"+std::to_string(lod)+" sole vertex has foot weight "+
                    std::to_string(footWeight)+"; its full perimeter must follow the nearest foot");
                ++soleVertices[nearest];
                lowestSole[nearest]=std::min(lowestSole[nearest],v.position.y);
            }
            if(v.position.y>asset.boundsMin.y+asset.params.height*.65f)
                for(int i=0;i<4;++i)
                    require(v.joints[i]<2 || v.weights[i]<1e-6f,"Upper mountain inherits a leg influence");
        }
        for(auto count:soleVertices) require(count>0,"A LOD is missing a weighted sole contact surface");
        if(asset.statistics.resolutions[lod]>=128)
            for(std::size_t leg=0;leg<soles.size();++leg)
                require(lowestSole[leg]<=soles[leg].y+radius*.008f,"A sculpted foot lost every ground support patch");
        for(std::size_t i=0;i<mesh.indices.size();i+=3)
        {
            std::uint32_t ids[3]={mesh.indices[i],mesh.indices[i+1],mesh.indices[i+2]};
            for(auto id:ids) require(id<mesh.vertices.size(),"Invalid mesh index");
            const auto& a=mesh.vertices[ids[0]].position;
            const auto& b=mesh.vertices[ids[1]].position;
            const auto& c=mesh.vertices[ids[2]].position;
            const auto face=glm::cross(b-a,c-a);
            const double area=glm::length(face);
            require(area>0,"Degenerate triangle");
            totalArea+=area;
            if(glm::dot(face,mesh.vertices[ids[0]].normal+mesh.vertices[ids[1]].normal+mesh.vertices[ids[2]].normal)>0)
                orientedArea+=area;
            for(int j=0;j<3;++j)
            {
                const auto lo=std::min(ids[j],ids[(j+1)%3]),hi=std::max(ids[j],ids[(j+1)%3]);
                ++edges[(std::uint64_t(lo)<<32)|hi];
            }
        }
        require(orientedArea>totalArea*.97,"Mesh winding disagrees with outward density normals");
        std::vector<std::vector<std::uint32_t>> neighbours(mesh.vertices.size());
        std::size_t badEdges=0,openEdges=0;
        for(const auto& edge:edges) if(edge.second!=2)
        {
            ++badEdges; openEdges+=edge.second==1;
            if(badEdges<=8)
            {
                const auto a=std::uint32_t(edge.first>>32),b=std::uint32_t(edge.first);
                const auto& av=mesh.vertices[a].position; const auto& bv=mesh.vertices[b].position;
                std::cerr<<"LOD"<<lod<<" edge valence "<<edge.second<<" length "<<glm::length(av-bv)
                    <<" a "<<av.x<<','<<av.y<<','<<av.z<<" b "<<bv.x<<','<<bv.y<<','<<bv.z<<'\n';
            }
        }
        require(!badEdges,"Open/nonmanifold surface in LOD"+std::to_string(lod)+": "+std::to_string(badEdges)+
            " bad edges ("+std::to_string(openEdges)+" open)");
        for(const auto& edge:edges)
        {
            const auto a=std::uint32_t(edge.first>>32),b=std::uint32_t(edge.first);
            neighbours[a].push_back(b); neighbours[b].push_back(a);
        }
        std::vector<bool> visited(mesh.vertices.size(),false);
        std::vector<std::uint32_t> pending{mesh.indices.front()};
        visited[pending.front()]=true;
        for(std::size_t next=0;next<pending.size();++next)
            for(auto vertex:neighbours[pending[next]]) if(!visited[vertex])
            { visited[vertex]=true; pending.push_back(vertex); }
        require(pending.size()==mesh.vertices.size(),"Detached fragments or unused vertices in body mesh");
    }
    std::cout<<"PASS shared rig, rest skinning, closed meshes, 1 m scale, decreasing LOD budgets\n";
}
void checkIk(const C::Colossus& asset)
{
    C::Pose rest; require(C::restPose(asset,rest),"Rest pose failed");
    for(std::size_t index=0;index<asset.legs.size();++index)
    {
        const auto& chain=asset.legs[index];
        const auto hip=chain.joints[0],knee=chain.joints[1],ankle=chain.joints[2];
        C::Pose identity;
        require(C::solveLegPose(asset,index,glm::vec3(rest.global[ankle][3]),identity),"Rest-target IK failed");
        for(std::size_t i=0;i<rest.global.size();++i)
            require(near(rest.global[i],identity.global[i],2e-4f),"Rest-target IK changes bind pose");
        const auto target=glm::vec3(rest.global[ankle][3])+glm::vec3(.01f,.045f,.025f)*asset.params.height;
        C::Pose pose; require(C::solveLegPose(asset,index,target,pose),"IK test target failed");
        require(near(glm::vec3(pose.global[ankle][3]),target,2e-4f),"IK misses reachable target");
        for(auto pair:{std::pair<unsigned,unsigned>(hip,knee),{knee,ankle}})
        {
            const auto length=[](const C::Pose& p,unsigned a,unsigned b){return glm::length(glm::vec3(p.global[a][3]-p.global[b][3]));};
            require(std::abs(length(rest,pair.first,pair.second)-length(pose,pair.first,pair.second))<2e-5f,"IK stretches limb");
        }
        const auto other=asset.legs[(index+1)%asset.legs.size()].joints;
        for(auto bone:other) require(near(pose.global[bone],rest.global[bone]),"IK moves another leg");
        std::size_t moved=0,unchanged=0;
        for(const auto& v:asset.lods[0].vertices)
        {
            const bool fixed=near(skinned(v,pose),v.position);
            if(fixed) ++unchanged; else ++moved;
            if(v.position.y>asset.boundsMin.y+asset.params.height*.65f)
                require(fixed,"Moving a leg deforms the upper massif");
        }
        require(moved>10 && unchanged>10,"Rig not connected to generated mesh");
        require(C::solveLegPose(asset,index,target+glm::vec3(100,50,100),pose),"Unreachable IK target rejected");
        for(const auto& m:pose.global) for(int c=0;c<4;++c) for(int r=0;r<4;++r)
            require(finite(m[c][r]),"Unreachable IK produced NaN");
    }
    std::cout<<"PASS six IK chains, length preservation, mesh deformation and opposite-leg isolation\n";
}
std::vector<std::uint8_t> bytes(const std::filesystem::path& path)
{
    std::ifstream input(path,std::ios::binary);
    require(bool(input),"Cannot open export");
    return {std::istreambuf_iterator<char>(input),{}};
}
std::uint32_t le32(const std::uint8_t* p)
{ return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24); }
void checkExport(const C::Colossus& asset,const std::filesystem::path& folder)
{
    const auto path=folder/"colossus.glb";
    std::string error; require(C::saveModel(asset,path.string(),error),"Export failed: "+error);
    const auto data=bytes(path);
    require(data.size()>28 && le32(data.data())==0x46546c67 && le32(data.data()+4)==2 &&
        le32(data.data()+8)==data.size(),"Invalid GLB header");
    const auto jsonLength=le32(data.data()+12);
    require(le32(data.data()+16)==0x4e4f534a && jsonLength+28ull<=data.size(),"Invalid JSON chunk");
    const auto json=Json::parse(data.begin()+20,data.begin()+20+jsonLength);
    const std::size_t binOffset=28+jsonLength;
    require(le32(data.data()+binOffset-4)==0x004e4942,"Missing GLB binary");
    const auto declared=json.at("buffers").at(0).at("byteLength").get<std::size_t>();
    require(binOffset+declared<=data.size(),"Buffer exceeds file");
    require(json.at("scenes").size()==3 && json.at("meshes").size()==3,"Export omitted a LOD");
    require(json.at("skins").size()==1,"LODs do not share one skin");
    const auto& skin=json.at("skins").at(0);
    require(skin.at("joints").size()==asset.bones.size(),"Export omitted bones");
    const auto pointer=[&](unsigned accessorId,std::size_t element,unsigned elementSize)
    {
        const auto& accessor=json.at("accessors").at(accessorId);
        const auto& view=json.at("bufferViews").at(accessor.at("bufferView").get<unsigned>());
        const auto stride=view.value("byteStride",elementSize);
        const auto offset=view.value("byteOffset",std::size_t(0))+accessor.value("byteOffset",std::size_t(0))+element*stride;
        require(offset+elementSize<=declared,"Accessor out of bounds");
        return data.data()+binOffset+offset;
    };
    const auto ibm=skin.at("inverseBindMatrices").get<unsigned>();
    for(std::size_t i=0;i<asset.bones.size();++i)
    {
        glm::mat4 matrix; std::memcpy(glm::value_ptr(matrix),pointer(ibm,i,64),64);
        require(near(matrix,asset.bones[i].inverseBind),"Export changes inverse bind");
    }
    for(std::size_t lod=0;lod<3;++lod)
    {
        const auto& primitive=json.at("meshes").at(lod).at("primitives").at(0);
        const auto& attributes=primitive.at("attributes");
        const auto& mesh=asset.lods[lod];
        for(const char* name:{"POSITION","NORMAL","JOINTS_0","WEIGHTS_0"})
            require(json.at("accessors").at(attributes.at(name).get<unsigned>()).at("count")==mesh.vertices.size(),"Invalid attribute count");
        require(json.at("accessors").at(primitive.at("indices").get<unsigned>()).at("count")==mesh.indices.size(),"Invalid index count");
        const auto jointAccessor=attributes.at("JOINTS_0").get<unsigned>();
        const unsigned component=json.at("accessors").at(jointAccessor).at("componentType");
        require(component==5121 || component==5123,"Invalid joint component type");
        for(std::size_t i=0;i<mesh.vertices.size();i+=std::max<std::size_t>(1,mesh.vertices.size()/100))
        {
            const auto* joints=pointer(jointAccessor,i,component==5121?4:8);
            glm::vec4 weights; std::memcpy(glm::value_ptr(weights),pointer(attributes.at("WEIGHTS_0").get<unsigned>(),i,16),16);
            glm::vec3 position; std::memcpy(glm::value_ptr(position),pointer(attributes.at("POSITION").get<unsigned>(),i,12),12);
            require(near(position,mesh.vertices[i].position),"Export changes positions");
            for(int k=0;k<4;++k)
            {
                const unsigned joint=component==5121?joints[k]:unsigned(joints[k*2])|(unsigned(joints[k*2+1])<<8);
                require(joint==mesh.vertices[i].joints[k] && std::abs(weights[k]-mesh.vertices[i].weights[k])<1e-5f,"Export changes skin");
            }
        }
        unsigned visibleMeshes=0;
        for(const auto& nodeId:json.at("scenes").at(lod).at("nodes"))
        {
            const auto& node=json.at("nodes").at(nodeId.get<unsigned>());
            if(node.contains("mesh")) { ++visibleMeshes; require(node.at("mesh")==lod && node.at("skin")==0,"Scene uses wrong LOD/skin"); }
        }
        require(visibleMeshes==1,"LOD meshes superimposed in export");
    }
    C::Colossus invalid=asset; invalid.lods[0].vertices[0].weights=glm::vec4(0);
    require(!C::saveModel(invalid,path.string(),error),"Exporter accepted invalid skin");
    require(bytes(path)==data,"Failed export damaged existing asset");
    std::cout<<"PASS portable GLB: three separate scenes, exact skin/accessors, safe failed export\n";
}
}
namespace
{
#include "gpu_state_fixture.hpp"
void checkLayout()
{
    const C::Params defaults;
    require(defaults.resolution==512,"Default grid is not 512^3");
    require(C::LegCount==6,"Expected six legs");
    const auto p=C::sanitize(defaults);
    const auto layout=C::makeLayout(p);
    std::vector<float> angles;
    for(const auto& leg:layout.legs)
    {
        const float radius=glm::length(glm::vec2(leg.hip.x,leg.hip.z));
        require(radius+p.legThickness*1.05f<p.baseRadius*.99f,"Leg root and its thickness protrude through the rim");
        require(leg.hip.y< p.legHeight+p.baseThickness,"Hip originates on top of mountain");
        require(leg.hip.y>leg.knee.y && leg.knee.y>leg.ankle.y,"Leg is not below massif");
        require(glm::length(glm::vec2(leg.ankle.x,leg.ankle.z))>radius,"Leg does not splay outward");
        float angle=std::atan2(leg.hip.z,leg.hip.x); if(angle<0) angle+=6.28318530718f;
        angles.push_back(angle);
    }
    std::sort(angles.begin(),angles.end());
    require(angles.size()==6,"Legs do not occupy six radial sectors");
    for(std::size_t i=0;i<angles.size();++i)
    {
        const float gap=(i+1<angles.size()?angles[i+1]:angles[0]+6.28318530718f)-angles[i];
        require(std::abs(gap-1.0471975512f)<.001f,"Leg roots are not distributed around the circumference");
    }
    C::Params invalid;
    invalid.height=std::numeric_limits<float>::quiet_NaN();
    invalid.baseRadius=std::numeric_limits<float>::infinity();
    invalid.resolution=2000000; invalid.noiseOctaves=1000000;
    const auto safe=C::sanitize(invalid);
    require(finite(safe.height) && finite(safe.baseRadius) && safe.resolution<=512 && safe.noiseOctaves<=8,
        "Unsafe settings accepted");
    std::cout<<"PASS 512^3 default, six inset leg roots, outward stance and finite parameter guards\n"<<std::flush;
}
void checkNative(const C::Colossus& asset)
{
    C::EngineAsset converted; std::string error;
    require(C::makeEngineAsset(asset,converted,error),"Native conversion failed: "+error);
    require(converted.skeleton.bones.size()==20,"Native bridge lost six-leg rig");
    for(std::size_t lod=0;lod<3;++lod)
        require(converted.lods[lod].vertices.size()==asset.lods[lod].vertices.size() &&
            converted.lods[lod].indices==asset.lods[lod].indices,"Native bridge lost GPU mesh");
}
void checkGpuCancellation()
{
    C::ColossusGpuGenerator gpu;
    C::Params p; p.resolution=512;
    require(gpu.start(p,ColossusTests::shaderDirectory()),"Cannot allocate requested 512^3 grid: "+gpu.error());
    require(gpu.busy(),"GPU start completed synchronously");
    gpu.cancel();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    while(gpu.busy())
    {
        gpu.tick();
        require(std::chrono::steady_clock::now()<deadline,"GPU cancellation did not finish");
        if(gpu.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    C::GpuSurface partial;
    require(!gpu.takeResult(partial),"Cancelled GPU job returned partial LODs");
    gpu.release();
    require(!gpu.start(p,"/nonexistent/endurance-colossus-shaders"),"Missing shaders silently fell back to CPU");
    require(!gpu.error().empty(),"Missing shaders had no error");
    gpu.release();
    require(glGetError()==GL_NO_ERROR,"GPU cancellation leaked an OpenGL error");
    std::cout<<"PASS actual 512^3 allocation/cancellation and missing-shader rejection\n"<<std::flush;
}
void same(const C::Colossus& a,const C::Colossus& b)
{
    for(std::size_t lod=0;lod<3;++lod)
    {
        require(a.lods[lod].indices==b.lods[lod].indices,"Nondeterministic topology");
        require(a.lods[lod].vertices.size()==b.lods[lod].vertices.size(),"Nondeterministic count");
        for(std::size_t i=0;i<a.lods[lod].vertices.size();++i)
        {
            const auto& av=a.lods[lod].vertices[i]; const auto& bv=b.lods[lod].vertices[i];
            require(av.position==bv.position && av.normal==bv.normal && av.joints==bv.joints && av.weights==bv.weights,
                "Nondeterministic vertices");
        }
    }
}
}
extern "C" int colossus_core_tests(const char* directory,int resolution,int single)
{
    try
    {
        glewExperimental=GL_TRUE; const auto glew=glewInit();
        require(glew==GLEW_OK || glew==GLEW_ERROR_NO_GLX_DISPLAY,"GLEW initialization failed");
        while(glGetError()!=GL_NO_ERROR) {}
        checkLayout();
        C::Params params; params.resolution=resolution;
        auto raw=ColossusTests::extract(params);
        C::GpuSurface copy;
        if(!single) copy=raw;
        const auto asset=C::buildColossus(std::move(raw));
        checkAsset(asset); checkUnderside(asset); checkIk(asset); checkNative(asset);
        checkExport(asset,directory); ColossusTests::capture(asset);
        std::cout<<"Actual GPU grid "<<params.resolution<<"^3; triangles";
        for(const auto& mesh:asset.lods) std::cout<<' '<<mesh.indices.size()/3;
        std::cout<<"\nGPU samples "<<asset.statistics.densitySamples
            <<"; peak bytes "<<asset.statistics.peakGpuBytes
            <<"; readback bytes "<<asset.statistics.readbackBytes
            <<"; GPU milliseconds "<<asset.statistics.gpuMilliseconds
            <<"; total generation milliseconds "<<asset.statistics.generationMilliseconds
            <<"\n"<<std::flush;
        if(single) return 0;
        const auto repeat=C::buildColossus(extractWithHostileState(params)); same(asset,repeat);
        copy.params.height=2;
        const auto scaled=C::buildColossus(std::move(copy));
        require(scaled.lods[0].indices==asset.lods[0].indices,"Scale changes topology");
        for(std::size_t i=0;i<asset.lods[0].vertices.size();++i)
            require(near(scaled.lods[0].vertices[i].position,asset.lods[0].vertices[i].position*2.0f),"Geometry scale mismatch");
        C::Pose a,b; require(C::restPose(asset,a)&&C::restPose(scaled,b),"Scaled rest pose failed");
        for(std::size_t i=0;i<a.global.size();++i)
            require(near(glm::vec3(b.global[i][3]),glm::vec3(a.global[i][3])*2.0f),"Rig scale mismatch");
        params.seed+=1; auto changedRaw=ColossusTests::extract(params);
        auto cancelledRaw=changedRaw;
        std::atomic_bool cancel{true}; const auto cancelled=C::buildColossus(std::move(cancelledRaw),&cancel);
        require(cancelled.cancelled && cancelled.bones.empty() && cancelled.lods[0].vertices.empty(),
            "Cancelled CPU finalizer returned partial asset");
        const auto changed=C::buildColossus(std::move(changedRaw));
        bool different=changed.lods[0].indices!=asset.lods[0].indices;
        if(!different) for(std::size_t i=0;i<changed.lods[0].vertices.size();++i)
            if(changed.lods[0].vertices[i].position!=asset.lods[0].vertices[i].position) { different=true; break; }
        require(different,"Seed has no effect");
        checkGpuCancellation();
        std::cout<<"PASS GPU repeatability, scale-independent shape/rig, seed and CPU finalizer cancellation\n"<<std::flush;
        return 0;
    }
    catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
