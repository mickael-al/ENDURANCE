#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "ProceduralColossusExport.hpp"
#include "ProceduralColossusRig.hpp"
#include "hv/cpputil/json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <glm/gtx/matrix_decompose.hpp>
#if defined(_WIN32)
#include <windows.h>
#endif

namespace EnduranceColossus
{
namespace
{
using Json=nlohmann::json;
using Bytes=std::vector<std::uint8_t>;
namespace fs=std::filesystem;
constexpr std::size_t MaxVertices=4000000;
constexpr std::size_t MaxIndices=24000000;

bool finite(float value)
{
    std::uint32_t bits=0;
    std::memcpy(&bits,&value,sizeof(bits));
    return (bits&0x7f800000u)!=0x7f800000u;
}
void require(bool condition,const char* message)
{ if (!condition) throw std::runtime_error(message); }
void append16(Bytes& bytes,std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value));
    bytes.push_back(static_cast<std::uint8_t>(value>>8));
}
void append32(Bytes& bytes,std::uint32_t value)
{ for (unsigned i=0;i<4;++i) bytes.push_back(static_cast<std::uint8_t>(value>>(i*8))); }
void appendFloat(Bytes& bytes,float value)
{
    std::uint32_t bits=0;
    std::memcpy(&bits,&value,sizeof(bits));
    append32(bytes,bits);
}
void align4(Bytes& bytes)
{ while (bytes.size()%4) bytes.push_back(0); }
Json vector(const glm::vec3& value)
{ return Json::array({value.x,value.y,value.z}); }

Json parameters(const Params& p)
{
    const float scalars[]{p.height,p.baseRadius,p.mountainHeight,p.baseThickness,
        p.legHeight,p.legThickness,p.legInset,p.legSplay,p.strataScale,
        p.fractureStrength,p.erosionStrength,p.detailStrength,
        p.rockLow.x,p.rockLow.y,p.rockLow.z,p.rockHigh.x,p.rockHigh.y,p.rockHigh.z};
    for (float value:scalars) require(finite(value),"Nonfinite authoring parameter.");
    require(p.height>0,"Height must be positive.");
    return {{"seed",p.seed},{"height",p.height},{"resolution",p.resolution},
        {"baseRadius",p.baseRadius},{"mountainHeight",p.mountainHeight},{"baseThickness",p.baseThickness},
        {"legHeight",p.legHeight},{"legThickness",p.legThickness},{"legInset",p.legInset},{"legSplay",p.legSplay},
        {"strataScale",p.strataScale},{"noiseOctaves",p.noiseOctaves},{"detailStrength",p.detailStrength},
        {"fractureStrength",p.fractureStrength},{"erosionStrength",p.erosionStrength},
        {"rockLow",vector(p.rockLow)},{"rockHigh",vector(p.rockHigh)}};
}

struct Writer
{
    Json document;
    Bytes binary;
    Writer()
    {
        document={{"asset",{{"version","2.0"},{"generator","ENDURANCE Stone Colossus Laboratory"}}},
            {"scene",0},{"scenes",Json::array()},{"nodes",Json::array()},
            {"meshes",Json::array()},{"bufferViews",Json::array()},{"accessors",Json::array()}};
    }
    int view(std::size_t start,std::size_t size,int target=0,int stride=0)
    {
        Json result={{"buffer",0},{"byteOffset",start},{"byteLength",size}};
        if (target) result["target"]=target;
        if (stride) result["byteStride"]=stride;
        const int index=static_cast<int>(document["bufferViews"].size());
        document["bufferViews"].push_back(result);
        return index;
    }
    int accessor(int bufferView,std::size_t count,const char* type,int componentType,int offset=0)
    {
        const int index=static_cast<int>(document["accessors"].size());
        document["accessors"].push_back({{"bufferView",bufferView},{"byteOffset",offset},
            {"componentType",componentType},{"count",count},{"type",type}});
        return index;
    }
    void mesh(const Mesh& mesh,std::size_t lod,std::size_t boneCount)
    {
        require(!mesh.vertices.empty() && mesh.vertices.size()<=MaxVertices &&
            !mesh.indices.empty() && mesh.indices.size()<=MaxIndices && mesh.indices.size()%3==0,
            "Invalid or oversized colossus mesh.");
        glm::vec3 low((std::numeric_limits<float>::max)()),high(-low);
        align4(binary);
        const auto start=binary.size();
        for (const auto& vertex:mesh.vertices)
        {
            const float attributes[]{vertex.position.x,vertex.position.y,vertex.position.z,
                vertex.normal.x,vertex.normal.y,vertex.normal.z,vertex.uv.x,vertex.uv.y,
                vertex.color.r,vertex.color.g,vertex.color.b,vertex.color.a};
            for (float value:attributes)
            { require(finite(value),"Nonfinite mesh attribute."); appendFloat(binary,value); }
            const float n2=glm::dot(vertex.normal,vertex.normal);
            require(n2>0.98f && n2<1.02f,"Mesh normals must be normalized.");
            for (int c=0;c<4;++c)
                require(vertex.color[c]>=0 && vertex.color[c]<=1,"Vertex colors must be linear values in [0,1].");
            for (auto joint:vertex.joints)
            { require(joint<boneCount,"Vertex joint index exceeds the skeleton."); append16(binary,joint); }
            float sum=0;
            for (int c=0;c<4;++c)
            {
                const float weight=vertex.weights[c];
                require(finite(weight) && weight>=0 && weight<=1,"Invalid skin weight.");
                sum+=weight;
                appendFloat(binary,weight);
            }
            require(std::abs(sum-1.0f)<0.0001f,"Skin weights must sum to one.");
            low=glm::min(low,vertex.position); high=glm::max(high,vertex.position);
        }
        // Explicit packing avoids GLM alignment/build flags leaking into glTF.
        const int vertices=view(start,binary.size()-start,34962,72);
        const int position=accessor(vertices,mesh.vertices.size(),"VEC3",5126,0);
        document["accessors"][position]["min"]=vector(low);
        document["accessors"][position]["max"]=vector(high);
        const int normal=accessor(vertices,mesh.vertices.size(),"VEC3",5126,12);
        const int uv=accessor(vertices,mesh.vertices.size(),"VEC2",5126,24);
        const int color=accessor(vertices,mesh.vertices.size(),"VEC4",5126,32);
        const int joints=accessor(vertices,mesh.vertices.size(),"VEC4",5123,48);
        const int weights=accessor(vertices,mesh.vertices.size(),"VEC4",5126,56);
        const auto indexStart=binary.size();
        for (auto index:mesh.indices)
        { require(index<mesh.vertices.size(),"Triangle index exceeds vertex count."); append32(binary,index); }
        const int indices=accessor(view(indexStart,binary.size()-indexStart,34963),mesh.indices.size(),"SCALAR",5125);
        const std::string name="StoneColossus_LOD"+std::to_string(lod);
        document["meshes"].push_back({{"name",name},{"primitives",Json::array({{
            {"attributes",{{"POSITION",position},{"NORMAL",normal},{"TEXCOORD_0",uv},
                {"COLOR_0",color},{"JOINTS_0",joints},{"WEIGHTS_0",weights}}},
            {"indices",indices},{"material",0},{"mode",4}}})}});
        document["nodes"].push_back({{"name",name},{"mesh",lod},{"skin",0},{"extras",{{"lod",lod}}}});
    }
    void skeleton(const Colossus& asset)
    {
        const std::size_t boneOffset=document["nodes"].size();
        std::size_t root=0;
        Json joints=Json::array();
        for (std::size_t i=0;i<asset.bones.size();++i)
        {
            const auto& bone=asset.bones[i];
            glm::vec3 scale,translation,skew;
            glm::quat rotation;
            glm::vec4 perspective;
            require(glm::decompose(bone.restLocal,scale,rotation,translation,skew,perspective),
                "Cannot decompose joint bind transform.");
            require(glm::length(skew)<0.0001f && glm::length(glm::vec3(perspective))<0.0001f &&
                std::abs(perspective.w-1.0f)<0.0001f,"Joint transforms may not contain shear or perspective.");
            rotation=glm::normalize(rotation);
            document["nodes"].push_back({{"name",bone.name},{"translation",vector(translation)},
                {"rotation",Json::array({rotation.x,rotation.y,rotation.z,rotation.w})},
                {"scale",vector(scale)}});
            joints.push_back(boneOffset+i);
            if (bone.parent<0) root=boneOffset+i;
        }
        for (std::size_t i=0;i<asset.bones.size();++i)
        {
            const int parent=asset.bones[i].parent;
            if (parent>=0) document["nodes"][boneOffset+static_cast<std::size_t>(parent)]["children"].push_back(boneOffset+i);
        }
        align4(binary);
        const auto start=binary.size();
        for (const auto& bone:asset.bones)
            for (int c=0;c<4;++c) for (int r=0;r<4;++r) appendFloat(binary,bone.inverseBind[c][r]);
        const int inverseBind=accessor(view(start,binary.size()-start),asset.bones.size(),"MAT4",5126);
        document["skins"]=Json::array({{{"name","StoneColossus_Rig"},{"skeleton",root},
            {"joints",joints},{"inverseBindMatrices",inverseBind}}});
        for (std::size_t lod=0;lod<LodCount;++lod)
            document["scenes"].push_back({{"name","StoneColossus_LOD"+std::to_string(lod)},
                {"nodes",Json::array({lod,root})}});
        Json chains=Json::array();
        for (const auto& leg:asset.legs)
            chains.push_back({{"joints",leg.joints},{"pole",vector(leg.pole)},{"footOffset",vector(leg.footOffset)}});
        document["extras"]={{"format","ENDURANCE.StoneColossus"},{"generatorVersion",GeneratorVersion},
            {"units","metres"},{"upAxis","+Y"},{"forwardAxis","+Z"},
            {"generation","GPU marching cubes"},{"fieldSamplesPerAxis",asset.params.resolution},
            {"lodSamplesPerAxis",asset.statistics.resolutions},{"legCount",LegCount},
            {"params",parameters(asset.params)},{"legs",chains},
            {"legJointIndexSpace","skin.joints"},{"lodScenes",Json::array({0,1,2})}};
    }
    Bytes complete()
    {
        document["materials"]=Json::array({{{"name","StoneColossus_Rock"},
            {"pbrMetallicRoughness",{{"baseColorFactor",Json::array({1,1,1,1})},
                {"metallicFactor",0},{"roughnessFactor",0.92}}},{"alphaMode","OPAQUE"},{"doubleSided",false}}});
        document["buffers"]=Json::array({{{"byteLength",binary.size()}}});
        align4(binary);
        std::string json=document.dump();
        while (json.size()%4) json.push_back(' ');
        const std::size_t size=12+8+json.size()+8+binary.size();
        require(size<(std::numeric_limits<std::uint32_t>::max)(),"Model exceeds the GLB size limit.");
        Bytes result; result.reserve(size);
        append32(result,0x46546c67u); append32(result,2); append32(result,static_cast<std::uint32_t>(size));
        append32(result,static_cast<std::uint32_t>(json.size())); append32(result,0x4e4f534au);
        result.insert(result.end(),json.begin(),json.end());
        append32(result,static_cast<std::uint32_t>(binary.size())); append32(result,0x004e4942u);
        result.insert(result.end(),binary.begin(),binary.end());
        return result;
    }
};

void publish(const fs::path& destination,const Bytes& bytes)
{
    require(!destination.filename().empty(),"A destination filename is required.");
    const fs::path parent=destination.has_parent_path()?destination.parent_path():fs::path(".");
    fs::create_directories(parent);
    static std::atomic<std::uint64_t> sequence{0};
    const auto clock=std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path directory;
    for (unsigned attempt=0;attempt<64;++attempt)
    {
        const fs::path candidate=parent/(".colossus-export-"+std::to_string(clock)+"-"+
            std::to_string(sequence.fetch_add(1,std::memory_order_relaxed)));
        std::error_code error;
        if (fs::create_directory(candidate,error)) { directory=candidate; break; }
        if (error && error!=std::errc::file_exists) throw std::runtime_error(error.message());
    }
    require(!directory.empty(),"Cannot reserve temporary export output.");
    struct Cleanup
    {
        fs::path path;
        ~Cleanup() { std::error_code ignored; fs::remove_all(path,ignored); }
    } cleanup{directory};
    const fs::path temporary=directory/"complete.glb";
    std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
    require(bool(file),"Cannot open temporary export output.");
    file.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    file.flush(); const bool written=file.good(); file.close();
    require(written && !file.fail(),"Cannot write complete export output.");
#if defined(_WIN32)
    if (!MoveFileExW(temporary.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace model: "+std::system_category().message(static_cast<int>(GetLastError())));
#else
    fs::rename(temporary,destination);
#endif
}
}

bool saveModel(const Colossus& asset,const std::string& path,std::string& error)
{
    error.clear();
    try
    {
        const fs::path destination=fs::u8path(path);
        require(destination.extension()==".glb","Use a .glb filename for the rigged colossus.");
        std::string rigError;
        if (!validateRig(asset,rigError)) throw std::runtime_error(rigError);
        std::size_t vertices=0,indices=0;
        for (const auto& mesh:asset.lods)
        {
            require(mesh.vertices.size()<=MaxVertices-vertices && mesh.indices.size()<=MaxIndices-indices,
                "Colossus exceeds the total export budget.");
            vertices+=mesh.vertices.size(); indices+=mesh.indices.size();
        }
        Writer writer;
        writer.binary.reserve(vertices*72+indices*4+asset.bones.size()*64);
        for (std::size_t lod=0;lod<LodCount;++lod) writer.mesh(asset.lods[lod],lod,asset.bones.size());
        writer.skeleton(asset);
        publish(destination,writer.complete());
        return true;
    }
    catch (const std::exception& exception)
    { error="Cannot export colossus: "+std::string(exception.what()); return false; }
}
}
