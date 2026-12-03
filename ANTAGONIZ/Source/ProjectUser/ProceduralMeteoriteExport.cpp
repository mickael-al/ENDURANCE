#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ProceduralMeteoriteExport.hpp"
#include "hv/cpputil/json.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace EnduranceMeteorite
{
namespace
{
using Json=nlohmann::json;
using Bytes=std::vector<std::uint8_t>;
namespace fs=std::filesystem;
void require(bool ok,const char* text) { if(!ok)throw std::runtime_error(text); }
bool finite(float v)
{ std::uint32_t bits;std::memcpy(&bits,&v,sizeof bits);return (bits&0x7f800000u)!=0x7f800000u; }
void uint32(Bytes& out,std::uint32_t v)
{ for(unsigned i=0;i<4;++i)out.push_back(std::uint8_t(v>>(i*8))); }
void scalar(Bytes& out,float v)
{ std::uint32_t bits;std::memcpy(&bits,&v,sizeof bits);uint32(out,bits); }
Json vector(const glm::vec3& v) { return Json::array({v.x,v.y,v.z}); }
struct Writer
{
    Json doc;Bytes bin;
    Writer()
    {
        doc={{"asset",{{"version","2.0"},{"generator","ENDURANCE Lunar Meteorite Laboratory"}}},
            {"scene",0},{"scenes",Json::array({{{"nodes",Json::array({0})}}})},
            {"nodes",Json::array()},{"meshes",Json::array()},{"accessors",Json::array()},
            {"bufferViews",Json::array()},{"extensionsUsed",Json::array({"MSFT_lod"})},
            {"materials",Json::array({{{"name","Lunar fractured rock"},{"doubleSided",false},
                {"pbrMetallicRoughness",{{"baseColorFactor",Json::array({1,1,1,1})},
                    {"metallicFactor",0},{"roughnessFactor",.93}}}}})}};
    }
    int view(std::size_t offset,std::size_t length,int target,int stride=0)
    {
        Json value={{"buffer",0},{"byteOffset",offset},{"byteLength",length},{"target",target}};
        if(stride)value["byteStride"]=stride;
        const auto id=int(doc["bufferViews"].size());doc["bufferViews"].push_back(value);return id;
    }
    int accessor(int bufferView,int byteOffset,std::size_t count,const char* type,int component)
    {
        const auto id=int(doc["accessors"].size());
        doc["accessors"].push_back({{"bufferView",bufferView},{"byteOffset",byteOffset},
            {"count",count},{"type",type},{"componentType",component}});return id;
    }
    void mesh(const Mesh& mesh,unsigned lod)
    {
        require(!mesh.vertices.empty()&&mesh.vertices.size()<=170000&&!mesh.indices.empty()&&
            mesh.indices.size()<=1000000&&mesh.indices.size()%3==0,"Invalid or oversized meteorite mesh.");
        glm::vec3 low((std::numeric_limits<float>::max)()),high(-low);
        const auto start=bin.size();
        for(const auto& v:mesh.vertices)
        {
            const float attributes[]{v.position.x,v.position.y,v.position.z,v.normal.x,v.normal.y,v.normal.z,
                v.uv.x,v.uv.y,v.color.r,v.color.g,v.color.b,v.color.a};
            for(float value:attributes){require(finite(value),"Nonfinite vertex attribute.");scalar(bin,value);}
            require(std::abs(glm::dot(v.normal,v.normal)-1)<.01f,"Normals must be unit vectors.");
            for(unsigned c=0;c<4;++c)require(v.color[c]>=0&&v.color[c]<=1,"Colors must be in [0,1].");
            low=glm::min(low,v.position);high=glm::max(high,v.position);
        }
        const int vertices=view(start,bin.size()-start,34962,48);
        const int position=accessor(vertices,0,mesh.vertices.size(),"VEC3",5126);
        doc["accessors"][position]["min"]=vector(low);doc["accessors"][position]["max"]=vector(high);
        const int normal=accessor(vertices,12,mesh.vertices.size(),"VEC3",5126);
        const int uv=accessor(vertices,24,mesh.vertices.size(),"VEC2",5126);
        const int color=accessor(vertices,32,mesh.vertices.size(),"VEC4",5126);
        const auto indexStart=bin.size();
        for(auto index:mesh.indices){require(index<mesh.vertices.size(),"Index out of range.");uint32(bin,index);}
        const int indices=accessor(view(indexStart,bin.size()-indexStart,34963),0,mesh.indices.size(),"SCALAR",5125);
        const auto name="LunarMeteorite_LOD"+std::to_string(lod);
        doc["meshes"].push_back({{"name",name},{"primitives",Json::array({{{"attributes",{
            {"POSITION",position},{"NORMAL",normal},{"TEXCOORD_0",uv},{"COLOR_0",color}}},
            {"indices",indices},{"material",0},{"mode",4}}})}});
        Json node={{"name",name},{"mesh",lod},{"extras",{{"lod",lod}}}};
        if(lod==0)node["extensions"]={{"MSFT_lod",{{"ids",Json::array({1,2})}}}};
        doc["nodes"].push_back(node);
    }
    Bytes complete(const Params& p)
    {
        doc["extras"]={{"enduranceMeteoriteVersion",1},{"units","metres"},{"lodNodes",Json::array({0,1,2})},
            {"parameters",{{"seed",p.seed},{"diameter",p.diameter},{"subdivisions",p.subdivisions},
                {"elongation",p.elongation},{"fractureStrength",p.fractureStrength},
                {"erosionStrength",p.erosionStrength},{"noiseOctaves",p.noiseOctaves},
                {"craterCount",p.craterCount},{"craterStrength",p.craterStrength},
                {"rockLow",vector(p.rockLow)},{"rockHigh",vector(p.rockHigh)}}}};
        doc["buffers"]=Json::array({{{"byteLength",bin.size()}}});
        std::string json=doc.dump();while(json.size()%4)json+=' ';
        Bytes result;result.reserve(28+json.size()+bin.size());
        uint32(result,0x46546c67u);uint32(result,2);uint32(result,std::uint32_t(28+json.size()+bin.size()));
        uint32(result,std::uint32_t(json.size()));uint32(result,0x4e4f534au);
        result.insert(result.end(),json.begin(),json.end());
        uint32(result,std::uint32_t(bin.size()));uint32(result,0x004e4942u);
        result.insert(result.end(),bin.begin(),bin.end());return result;
    }
};
void publish(const fs::path& destination,const Bytes& data)
{
    const auto parent=destination.has_parent_path()?destination.parent_path():fs::path(".");
    fs::create_directories(parent);
    static std::atomic_uint64_t sequence{0};
    const auto tick=std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path directory;
    for(unsigned attempt=0;attempt<64;++attempt)
    {
        const auto candidate=parent/(".meteorite-export-"+std::to_string(tick)+"-"+std::to_string(sequence.fetch_add(1)));
        std::error_code error;
        if(fs::create_directory(candidate,error)){directory=candidate;break;}
        if(error&&error!=std::errc::file_exists)throw std::runtime_error(error.message());
    }
    require(!directory.empty(),"Cannot reserve temporary export.");
    struct Cleanup{fs::path path;~Cleanup(){std::error_code ignored;fs::remove_all(path,ignored);}}cleanup{directory};
    const auto temporary=directory/"complete.glb";
    std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
    require(bool(file),"Cannot open export file.");
    file.write(reinterpret_cast<const char*>(data.data()),std::streamsize(data.size()));
    file.flush();const bool good=file.good();file.close();require(good&&!file.fail(),"Cannot write complete export.");
#if defined(_WIN32)
    if(!MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace meteorite export.");
#else
    fs::rename(temporary,destination);
#endif
}
}
bool saveModel(const Meteorite& asset,const std::string& path,std::string& error)
{
    error.clear();
    try
    {
        const auto destination=fs::u8path(path);
        require(destination.extension()==".glb","Choose a .glb export filename.");
        require(!asset.cancelled,"Cancelled generation cannot be exported.");
        Writer writer;
        for(unsigned lod=0;lod<LodCount;++lod)writer.mesh(asset.lods[lod],lod);
        publish(destination,writer.complete(sanitize(asset.params)));return true;
    }
    catch(const std::exception& e){error="Cannot export meteorite: "+std::string(e.what());return false;}
}
}
