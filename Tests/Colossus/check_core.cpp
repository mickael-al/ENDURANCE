#include "ProceduralColossus.hpp"
#include "ProceduralColossusRig.hpp"
#include "ProceduralColossusExport.hpp"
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
void checkAsset(const C::Colossus& asset)
{
    std::string error; require(C::validateRig(asset,error),"Rig: "+error);
    require(asset.bones.size()>=15 && asset.bones.size()<=64,"Unexpected rig size");
    C::Pose rest; require(C::restPose(asset,rest),"Cannot evaluate rest pose");
    require(std::abs((asset.boundsMax.y-asset.boundsMin.y)-asset.params.height)<1e-4f,"Incorrect target height");
    require(std::abs(asset.boundsMin.y)<1e-4f,"Soles are not on y=0");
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
        }
        for(std::size_t i=0;i<mesh.indices.size();i+=3)
        {
            std::uint32_t ids[3]={mesh.indices[i],mesh.indices[i+1],mesh.indices[i+2]};
            for(auto id:ids) require(id<mesh.vertices.size(),"Invalid mesh index");
            const auto& a=mesh.vertices[ids[0]].position;
            const auto& b=mesh.vertices[ids[1]].position;
            const auto& c=mesh.vertices[ids[2]].position;
            require(glm::length(glm::cross(b-a,c-a))>0,"Degenerate triangle");
            for(int j=0;j<3;++j)
            {
                const auto lo=std::min(ids[j],ids[(j+1)%3]),hi=std::max(ids[j],ids[(j+1)%3]);
                ++edges[(std::uint64_t(lo)<<32)|hi];
            }
        }
        std::vector<std::vector<std::uint32_t>> neighbours(mesh.vertices.size());
        for(const auto& edge:edges)
        {
            require(edge.second==2,"Open or nonmanifold generated surface");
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
        const auto other=asset.legs[(index+1)%4].joints;
        for(auto bone:other) require(near(pose.global[bone],rest.global[bone]),"IK moves another leg");
        std::size_t moved=0,unchanged=0;
        for(const auto& v:asset.lods[0].vertices)
            if(near(skinned(v,pose),v.position)) ++unchanged; else ++moved;
        require(moved>10 && unchanged>10,"Rig not connected to generated mesh");
        require(C::solveLegPose(asset,index,target+glm::vec3(100,50,100),pose),"Unreachable IK target rejected");
        for(const auto& m:pose.global) for(int c=0;c<4;++c) for(int r=0;r<4;++r)
            require(finite(m[c][r]),"Unreachable IK produced NaN");
    }
    std::cout<<"PASS four IK chains, length preservation, mesh deformation and opposite-leg isolation\n";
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
int main(int argc,char** argv)
{
    try
    {
        require(argc==2,"Pass disposable export directory");
        C::Params params; params.resolution=32;
        const auto asset=C::generate(params); checkAsset(asset); checkIk(asset); checkExport(asset,argv[1]);
        const auto repeat=C::generate(params);
        for(std::size_t lod=0;lod<3;++lod)
        {
            require(asset.lods[lod].indices==repeat.lods[lod].indices,"Nondeterministic topology");
            require(asset.lods[lod].vertices.size()==repeat.lods[lod].vertices.size(),"Nondeterministic count");
            for(std::size_t i=0;i<asset.lods[lod].vertices.size();++i)
            { const auto& a=asset.lods[lod].vertices[i]; const auto& b=repeat.lods[lod].vertices[i];
              require(a.position==b.position && a.normal==b.normal && a.joints==b.joints && a.weights==b.weights,"Nondeterministic vertices"); }
        }
        params.height=2;
        const auto scaled=C::generate(params);
        require(scaled.lods[0].indices==asset.lods[0].indices,"Scale changes topology");
        for(std::size_t i=0;i<asset.lods[0].vertices.size();++i)
            require(near(scaled.lods[0].vertices[i].position,asset.lods[0].vertices[i].position*2.0f),"Geometry scale mismatch");
        C::Pose a,b; require(C::restPose(asset,a)&&C::restPose(scaled,b),"Scaled rest pose failed");
        for(std::size_t i=0;i<a.global.size();++i) require(near(glm::vec3(b.global[i][3]),glm::vec3(a.global[i][3])*2.0f),"Rig scale mismatch");
        params.seed+=1; const auto changed=C::generate(params);
        bool different=changed.lods[0].indices!=scaled.lods[0].indices;
        if(!different) for(std::size_t i=0;i<changed.lods[0].vertices.size();++i)
            if(changed.lods[0].vertices[i].position!=scaled.lods[0].vertices[i].position) { different=true; break; }
        require(different,"Seed has no effect");
        std::atomic_bool cancel{true}; const auto cancelled=C::generate(params,&cancel);
        require(cancelled.cancelled && cancelled.bones.empty() && cancelled.lods[0].vertices.empty(),"Cancelled generator returned partial asset");
        params.height=std::numeric_limits<float>::quiet_NaN(); params.bodyWidth=std::numeric_limits<float>::infinity(); params.resolution=2000000;
        const auto safe=C::sanitize(params);
        require(finite(safe.height) && finite(safe.bodyWidth) && safe.resolution<=112,"Unsafe settings accepted");
        C::Params fractured; fractured.resolution=32; fractured.seed=17;
        fractured.bodyLength=.7f; fractured.bodyWidth=.55f; fractured.legThickness=.21f;
        fractured.fractureStrength=1.5f; fractured.erosionStrength=1.5f;
        checkAsset(C::generate(fractured));
        std::cout<<"PASS repeatability, scale-independent shape/rig, seed, cancellation, finite guards, extreme geology\n";
        return 0;
    }
    catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
