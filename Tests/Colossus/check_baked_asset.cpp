#include "ColossusBakedAsset.hpp"
#include "ProceduralColossusExport.hpp"
#include "hv/cpputil/json.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
using namespace EnduranceColossus;
using Json=nlohmann::json;
using Bytes=std::vector<std::uint8_t>;
void require(bool condition,const std::string& message)
{ if(!condition) throw std::runtime_error(message); }
std::uint32_t u32(const std::uint8_t* p)
{ return std::uint32_t(p[0])|(std::uint32_t(p[1])<<8)|(std::uint32_t(p[2])<<16)|(std::uint32_t(p[3])<<24); }
void append(Bytes& bytes,std::uint32_t n)
{ for(unsigned j=0;j<4;++j) bytes.push_back(std::uint8_t(n>>(8*j))); }
void write(const std::filesystem::path& path,const Bytes& data)
{
    std::ofstream out(path,std::ios::binary); out.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    require(bool(out),"Cannot write test fixture.");
}
Bytes read(const std::filesystem::path& path)
{
    std::ifstream in(path,std::ios::binary|std::ios::ate); require(bool(in),"Cannot read fixture.");
    Bytes bytes(static_cast<std::size_t>(in.tellg())); in.seekg(0);
    in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size())); return bytes;
}
Bytes rebuild(Json document,Bytes binary)
{
    std::string json=document.dump(); while(json.size()%4) json+=' ';
    while(binary.size()%4) binary.push_back(0);
    Bytes bytes; append(bytes,0x46546c67u); append(bytes,2);
    append(bytes,std::uint32_t(28+json.size()+binary.size()));
    append(bytes,std::uint32_t(json.size())); append(bytes,0x4e4f534au);
    bytes.insert(bytes.end(),json.begin(),json.end());
    append(bytes,std::uint32_t(binary.size())); append(bytes,0x004e4942u);
    bytes.insert(bytes.end(),binary.begin(),binary.end()); return bytes;
}
Colossus fixture()
{
    Colossus source;
    std::vector<glm::mat4> globals;
    auto bone=[&](const std::string& name,int parent,glm::vec3 global)
    {
        Bone b; b.name=name; b.parent=parent;
        const auto matrix=glm::translate(glm::mat4(1),global);
        b.restLocal=parent<0?matrix:glm::inverse(globals[std::size_t(parent)])*matrix;
        b.inverseBind=glm::inverse(matrix); source.bones.push_back(b); globals.push_back(matrix);
    };
    bone("Root",-1,{0,0,0}); bone("Massif",0,{0,.5f,0});
    for(std::size_t l=0;l<LegCount;++l)
    {
        const float angle=float(l)*6.28318530718f/float(LegCount);
        const glm::vec3 radial(std::sin(angle),0,std::cos(angle));
        const auto upper=std::uint16_t(source.bones.size());
        bone("Upper"+std::to_string(l),1,radial*.3f+glm::vec3(0,.5f,0));
        bone("Lower"+std::to_string(l),upper,radial*.4f+glm::vec3(0,.25f,0));
        bone("Foot"+std::to_string(l),upper+1,radial*.5f+glm::vec3(0,.05f,0));
        source.legs[l].joints={{upper,std::uint16_t(upper+1),std::uint16_t(upper+2)}};
        source.legs[l].pole=radial;
        source.legs[l].footOffset={0,-.05f,0};
    }
    for(std::size_t l=0;l<LodCount;++l)
    {
        auto& mesh=source.lods[l];
        for(unsigned i=0;i<4;++i)
        {
            Vertex v; v.position={i==1?1.0f:0.0f,i==2?1.0f:0.0f,i==3?1.0f:0.0f};
            v.normal={0,1,0}; v.uv={.2f,.8f}; v.color={.2f,.3f,.4f,1};
            v.joints={{0,1,2,3}}; v.weights={.1f,.2f,.3f,.4f}; mesh.vertices.push_back(v);
        }
        mesh.indices={0,2,1,0,1,3,1,2,3,2,0,3}; source.statistics.resolutions[l]=512>>l;
    }
    return source;
}
void tests(const std::filesystem::path& directory)
{
    const auto path=directory/"source.glb",bad=directory/"bad.glb";
    std::string error; const auto input=fixture();
    require(saveModel(input,path.string(),error),"Export failed: "+error);
    Colossus output; require(loadBakedColossus(path.string(),output,error),"Load failed: "+error);
    require(error.empty() && output.bones.size()==20 && output.params.seed==input.params.seed,"Recipe mismatch.");
    require(output.boundsMin==glm::vec3(0) && output.boundsMax==glm::vec3(1),"Wrong mesh bounds.");
    for(std::size_t l=0;l<LodCount;++l)
    {
        require(output.lods[l].indices==input.lods[l].indices && output.lods[l].vertices.size()==4,"Mesh mismatch.");
        require(output.statistics.resolutions[l]==input.statistics.resolutions[l],"LOD metadata mismatch.");
        for(unsigned i=0;i<4;++i)
        {
            const auto& a=input.lods[l].vertices[i]; const auto& b=output.lods[l].vertices[i];
            require(a.position==b.position && a.normal==b.normal && a.uv==b.uv && a.color==b.color &&
                a.joints==b.joints && a.weights==b.weights,"Vertex round-trip changed attributes.");
        }
    }
    for(std::size_t i=0;i<input.bones.size();++i)
    {
        require(output.bones[i].name==input.bones[i].name && output.bones[i].parent==input.bones[i].parent,"Rig hierarchy changed.");
        for(unsigned c=0;c<4;++c) for(unsigned r=0;r<4;++r)
            require(std::abs(output.bones[i].restLocal[c][r]-input.bones[i].restLocal[c][r])<1e-6f,"Bind pose changed.");
    }
    for(std::size_t l=0;l<LegCount;++l)
        require(input.legs[l].joints==output.legs[l].joints && input.legs[l].pole==output.legs[l].pole &&
            input.legs[l].footOffset==output.legs[l].footOffset,"IK recipe changed.");
    output.params.seed=1234;
    auto rejected=[&](const Bytes& bytes)
    {
        write(bad,bytes);
        require(!loadBakedColossus(bad.string(),output,error),"Malformed GLB accepted.");
        require(!error.empty() && output.params.seed==1234 && output.lods[0].vertices.size()==4,"Failure modified previous output.");
    };
    auto bytes=read(path); const auto jsonLength=u32(bytes.data()+12);
    const auto doc=Json::parse(bytes.begin()+20,bytes.begin()+20+jsonLength);
    const Bytes bin(bytes.begin()+28+jsonLength,bytes.end());
    auto modified=bytes; modified[8]=0; rejected(modified);
    modified=bytes; modified.pop_back(); rejected(modified);
    auto edit=doc; edit["accessors"][0]["count"]=-1; rejected(rebuild(edit,bin));
    edit=doc; edit["accessors"][0]["count"]=std::uint64_t(1)<<60; rejected(rebuild(edit,bin));
    edit=doc; edit["bufferViews"][0]["byteOffset"]=std::uint64_t(1)<<60; rejected(rebuild(edit,bin));
    edit=doc; edit["bufferViews"][0]["byteStride"]=0; rejected(rebuild(edit,bin));
    edit=doc; edit["bufferViews"][0]["byteLength"]=4; rejected(rebuild(edit,bin));
    edit=doc; edit["accessors"][0]["sparse"]={}; rejected(rebuild(edit,bin));
    edit=doc; edit["extras"]["generatorVersion"]=GeneratorVersion+1; rejected(rebuild(edit,bin));
    edit=doc; edit["extras"]["legs"][1]["joints"]=edit["extras"]["legs"][0]["joints"]; rejected(rebuild(edit,bin));
    edit=doc; edit["nodes"][3]["children"].push_back(3); rejected(rebuild(edit,bin));
    edit=doc; edit["extras"]["lodScenes"][2]=0; rejected(rebuild(edit,bin));
    edit=doc; edit["buffers"][0]["uri"]="anything.bin"; rejected(rebuild(edit,bin));
    modified=bin; modified[0]=0;modified[1]=0;modified[2]=0xc0;modified[3]=0x7f; rejected(rebuild(doc,modified)); // NaN position.
    modified=bin; modified[48]=20; rejected(rebuild(doc,modified)); // joint out of bounds.
    const auto indexAccessor=doc["meshes"][0]["primitives"][0]["indices"].get<std::size_t>();
    const auto view=doc["accessors"][indexAccessor]["bufferView"].get<std::size_t>();
    const auto offset=doc["bufferViews"][view]["byteOffset"].get<std::size_t>();
    modified=bin; modified[offset]=4; rejected(rebuild(doc,modified));
    const std::string pointer="version https://git-lfs.github.com/spec/v1\noid sha256:0000\nsize 100\n";
    rejected(Bytes(pointer.begin(),pointer.end())); require(error.find("git lfs pull")!=std::string::npos,"No LFS diagnostic.");
    std::atomic_bool cancel{true}; require(!loadBakedColossus(path.string(),output,error,&cancel),"Cancellation ignored.");
    require(output.params.seed==1234,"Cancellation changed previous output.");
}
}
int main(int argc,char** argv)
{
    if(argc<2) return 2;
    try
    {
        tests(argv[1]);
        if(argc>2)
        {
            EnduranceColossus::Colossus asset; std::string error;
            require(EnduranceColossus::loadBakedColossus(argv[2],asset,error),error);
            std::cout<<"Actual asset triangles: "<<asset.statistics.triangles[0]<<" / "<<asset.statistics.triangles[1]<<" / "<<asset.statistics.triangles[2]<<'\n';
        }
    }
    catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n';return 1; }
    std::cout<<"PASS baked colossus: all LODs, rig, IK metadata, bounded accessors, corruption, LFS, cancellation\n";
}
