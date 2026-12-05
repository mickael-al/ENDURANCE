#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ColossusBakedAsset.hpp"
#include "ProceduralColossusRig.hpp"
#include "hv/cpputil/json.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace EnduranceColossus
{
namespace
{
using Json=nlohmann::json;
constexpr std::size_t MaxFileBytes=1024ull*1024*1024;
constexpr std::size_t MaxJsonBytes=8*1024*1024;
constexpr std::size_t MaxVertices=4000000,MaxIndices=24000000;
void require(bool condition,const char* message)
{ if (!condition) throw std::runtime_error(message); }
void cancellation(const std::atomic_bool* cancel)
{ require(!cancel || !cancel->load(std::memory_order_relaxed),"Colossus loading cancelled."); }
bool finite(float value)
{
    std::uint32_t bits=0; std::memcpy(&bits,&value,sizeof bits);
    return (bits&0x7f800000u)!=0x7f800000u;
}
std::uint32_t u32(const std::uint8_t* p)
{ return std::uint32_t(p[0]) | (std::uint32_t(p[1])<<8) | (std::uint32_t(p[2])<<16) | (std::uint32_t(p[3])<<24); }
std::size_t integer(const Json& value,std::size_t maximum,const char* message)
{
    require(value.is_number_integer(),message);
    if (value.is_number_unsigned())
    {
        const auto n=value.get<std::uint64_t>(); require(n<=maximum,message); return std::size_t(n);
    }
    const auto n=value.get<std::int64_t>();
    require(n>=0 && std::uint64_t(n)<=maximum,message); return std::size_t(n);
}
std::size_t index(const Json& value,const Json& array)
{
    require(array.is_array() && !array.empty(),"Missing colossus GLB array.");
    return integer(value,array.size()-1,"Colossus GLB reference out of bounds.");
}
float number(const Json& value)
{
    require(value.is_number(),"Expected a numeric colossus attribute.");
    const double n=value.get<double>();
    require(n>=-double((std::numeric_limits<float>::max)()) && n<=double((std::numeric_limits<float>::max)()),
        "Nonfinite or oversized colossus attribute.");
    const float f=float(n); require(finite(f),"Nonfinite colossus attribute."); return f;
}
glm::vec3 vector3(const Json& value)
{
    require(value.is_array() && value.size()==3,"Expected a three-component colossus vector.");
    return {number(value[0]),number(value[1]),number(value[2])};
}
void read(std::ifstream& stream,void* out,std::size_t length,const std::atomic_bool* cancel)
{
    auto* bytes=static_cast<char*>(out);
    while(length)
    {
        cancellation(cancel);
        const auto batch=(std::min)(length,std::size_t(1024*1024));
        stream.read(bytes,std::streamsize(batch));
        require(std::size_t(stream.gcount())==batch,"Truncated colossus GLB.");
        bytes+=batch; length-=batch;
    }
}
struct Accessor
{
    const std::uint8_t* data=nullptr;
    std::size_t count=0,stride=0;
    float f(std::size_t element,unsigned component) const
    {
        const auto bits=u32(data+element*stride+component*4);
        float value; std::memcpy(&value,&bits,4);
        require(finite(value),"Nonfinite colossus mesh or bind matrix."); return value;
    }
    std::uint16_t joint(std::size_t element,unsigned component) const
    {
        const auto* p=data+element*stride+component*2;
        return std::uint16_t(std::uint16_t(p[0]) | (std::uint16_t(p[1])<<8));
    }
    std::uint32_t id(std::size_t element) const { return u32(data+element*stride); }
};
struct Reader
{
    Json document;
    std::vector<std::uint8_t> binary;
    const std::atomic_bool* cancel;
    Accessor accessor(const Json& id,const char* type,unsigned componentType,unsigned components,std::size_t limit) const
    {
        const auto& accessors=document.at("accessors");
        const auto& a=accessors[index(id,accessors)];
        require(!a.contains("sparse") && !a.value("normalized",false) &&
            a.at("type")==type && a.at("componentType")==componentType,
            "Unsupported colossus GLB accessor layout.");
        const auto count=integer(a.at("count"),limit,"Oversized colossus GLB accessor.");
        require(count>0,"Empty colossus GLB accessor.");
        const auto& views=document.at("bufferViews");
        const auto& v=views[index(a.at("bufferView"),views)];
        require(v.at("buffer")==0,"Colossus GLB must use one embedded buffer.");
        const auto start=integer(v.value("byteOffset",Json(0)),binary.size(),"Invalid GLB buffer offset.");
        const auto size=integer(v.at("byteLength"),binary.size()-start,"Invalid GLB buffer length.");
        const auto offset=integer(a.value("byteOffset",Json(0)),size,"Invalid GLB accessor offset.");
        const std::size_t componentBytes=componentType==5123?2:4;
        const std::size_t bytes=componentBytes*components;
        const std::size_t stride=integer(v.value("byteStride",Json(bytes)),252,"Invalid GLB accessor stride.");
        require(stride>=bytes && stride%componentBytes==0 && (start+offset)%componentBytes==0,
            "Misaligned colossus GLB accessor.");
        require(bytes<=size-offset && count-1<=(size-offset-bytes)/stride,
            "Colossus GLB accessor exceeds its buffer view.");
        return {binary.data()+start+offset,count,stride};
    }
    Params params(const Json& p) const
    {
        Params result;
        result.seed=std::uint32_t(integer(p.at("seed"),0xffffffffu,"Invalid seed."));
        result.resolution=int(integer(p.at("resolution"),512,"Invalid colossus field resolution."));
        result.noiseOctaves=int(integer(p.at("noiseOctaves"),16,"Invalid noise octave count."));
#define READ_SCALAR(name) result.name=number(p.at(#name))
        READ_SCALAR(height); READ_SCALAR(baseRadius); READ_SCALAR(mountainHeight); READ_SCALAR(baseThickness);
        READ_SCALAR(legHeight); READ_SCALAR(legThickness); READ_SCALAR(legInset); READ_SCALAR(legSplay);
        READ_SCALAR(strataScale); READ_SCALAR(fractureStrength); READ_SCALAR(erosionStrength); READ_SCALAR(detailStrength);
#undef READ_SCALAR
        result.rockLow=vector3(p.at("rockLow")); result.rockHigh=vector3(p.at("rockHigh"));
        require(result.height>0 && result.height<=100000 && result.baseRadius>0 && result.legHeight>0 &&
            result.legThickness>0 && result.resolution>=8 && result.noiseOctaves>0,"Invalid colossus authoring dimensions.");
        for(int i=0;i<3;++i) require(result.rockLow[i]>=0 && result.rockLow[i]<=1 &&
            result.rockHigh[i]>=0 && result.rockHigh[i]<=1,"Invalid colossus rock palette.");
        return result;
    }
    void skeleton(Colossus& result) const
    {
        const auto& skins=document.at("skins");
        require(skins.is_array() && skins.size()==1,"Expected one shared colossus skin.");
        const auto& skin=skins[0]; const auto& joints=skin.at("joints");
        require(joints.is_array() && joints.size()==2+LegCount*3,"Expected the twenty-joint colossus rig.");
        const auto& nodes=document.at("nodes");
        require(nodes.is_array() && nodes.size()==LodCount+joints.size(),"Unexpected colossus scene hierarchy.");
        const auto inverse=accessor(skin.at("inverseBindMatrices"),"MAT4",5126,16,joints.size());
        require(inverse.count==joints.size(),"Mismatched inverse bind count.");
        std::unordered_map<std::size_t,std::size_t> jointIDs;
        for(std::size_t i=0;i<joints.size();++i)
            require(jointIDs.emplace(index(joints[i],nodes),i).second,"Duplicate skin joint.");
        result.bones.resize(joints.size());
        for(std::size_t i=0;i<joints.size();++i)
        {
            auto& bone=result.bones[i]; const auto& node=nodes[index(joints[i],nodes)];
            bone.name=node.at("name").get<std::string>();
            require(bone.name.size()<=256 && !node.contains("matrix") && !node.contains("mesh") &&
                !node.contains("skin"),"Unsupported colossus joint node.");
            const auto t=vector3(node.at("translation")),s=vector3(node.at("scale"));
            require(s.x>0 && s.y>0 && s.z>0,"Invalid colossus joint scale.");
            const auto& q=node.at("rotation");
            require(q.is_array() && q.size()==4,"Invalid colossus joint rotation.");
            glm::quat rotation(number(q[3]),number(q[0]),number(q[1]),number(q[2]));
            const float length2=glm::dot(rotation,rotation);
            require(finite(length2) && std::abs(length2-1.0f)<.001f,"Colossus joint quaternion is not normalized.");
            bone.restLocal=glm::translate(glm::mat4(1),t)*glm::mat4_cast(glm::normalize(rotation))*glm::scale(glm::mat4(1),s);
            for(unsigned c=0;c<4;++c) for(unsigned r=0;r<4;++r) bone.inverseBind[c][r]=inverse.f(i,c*4+r);
            if(node.contains("children"))
            {
                const auto& children=node.at("children");
                require(children.is_array() && children.size()<=joints.size(),"Invalid colossus children.");
                for(const auto& child:children)
                {
                    const auto found=jointIDs.find(index(child,nodes));
                    require(found!=jointIDs.end() && found->second>i,"Invalid colossus joint parent order.");
                    auto& childBone=result.bones[found->second];
                    require(childBone.parent==-1,"Colossus joint has multiple parents."); childBone.parent=int(i);
                }
            }
        }
        require(index(skin.at("skeleton"),nodes)==index(joints[0],nodes),"Colossus root joint mismatch.");
        const auto& legs=document.at("extras").at("legs");
        require(legs.is_array() && legs.size()==LegCount,"Missing six-leg IK metadata.");
        std::unordered_set<std::size_t> used;
        for(std::size_t l=0;l<LegCount;++l)
        {
            const auto& source=legs[l]; auto& leg=result.legs[l];
            const auto& chain=source.at("joints");
            require(chain.is_array() && chain.size()==3,"Invalid leg IK chain.");
            for(unsigned j=0;j<3;++j)
            {
                const auto id=integer(chain[j],joints.size()-1,"Invalid IK joint index.");
                require(used.insert(id).second,"Overlapping colossus leg chains."); leg.joints[j]=std::uint16_t(id);
            }
            leg.pole=vector3(source.at("pole")); leg.footOffset=vector3(source.at("footOffset"));
        }
        std::string error; if (!validateRig(result,error)) throw std::runtime_error(error);
    }
    void mesh(Colossus& result,std::size_t lod,std::size_t meshID) const
    {
        cancellation(cancel);
        const auto& primitives=document.at("meshes")[meshID].at("primitives");
        require(primitives.is_array() && primitives.size()==1,"Expected one primitive per colossus LOD.");
        const auto& primitive=primitives[0]; require(primitive.value("mode",4)==4,"Colossus must contain triangles.");
        const auto& attrs=primitive.at("attributes");
        const auto pos=accessor(attrs.at("POSITION"),"VEC3",5126,3,MaxVertices);
        const auto normal=accessor(attrs.at("NORMAL"),"VEC3",5126,3,MaxVertices);
        const auto uv=accessor(attrs.at("TEXCOORD_0"),"VEC2",5126,2,MaxVertices);
        const auto color=accessor(attrs.at("COLOR_0"),"VEC4",5126,4,MaxVertices);
        const auto joints=accessor(attrs.at("JOINTS_0"),"VEC4",5123,4,MaxVertices);
        const auto weights=accessor(attrs.at("WEIGHTS_0"),"VEC4",5126,4,MaxVertices);
        const auto ids=accessor(primitive.at("indices"),"SCALAR",5125,1,MaxIndices);
        require(pos.count==normal.count && pos.count==uv.count && pos.count==color.count &&
            pos.count==joints.count && pos.count==weights.count && ids.count%3==0,"Inconsistent colossus mesh accessors.");
        auto& mesh=result.lods[lod]; mesh.vertices.resize(pos.count); mesh.indices.resize(ids.count);
        for(std::size_t i=0;i<pos.count;++i)
        {
            if((i&4095)==0) cancellation(cancel);
            auto& v=mesh.vertices[i];
            for(unsigned c=0;c<3;++c) { v.position[c]=pos.f(i,c); v.normal[c]=normal.f(i,c); }
            v.uv={uv.f(i,0),uv.f(i,1)};
            const float n2=glm::dot(v.normal,v.normal);
            require(finite(n2) && n2>.98f && n2<1.02f,"Colossus normals must be normalized.");
            float sum=0;
            for(unsigned c=0;c<4;++c)
            {
                v.color[c]=color.f(i,c); v.joints[c]=joints.joint(i,c); v.weights[c]=weights.f(i,c);
                require(v.color[c]>=0 && v.color[c]<=1 && v.joints[c]<result.bones.size() &&
                    v.weights[c]>=0 && v.weights[c]<=1,"Invalid colossus color or skin influence.");
                sum+=v.weights[c];
            }
            require(std::abs(sum-1.0f)<.0002f,"Colossus skin weights must sum to one.");
            result.boundsMin=glm::min(result.boundsMin,v.position); result.boundsMax=glm::max(result.boundsMax,v.position);
        }
        for(std::size_t i=0;i<ids.count;++i)
        {
            if((i&16383)==0) cancellation(cancel);
            mesh.indices[i]=ids.id(i); require(mesh.indices[i]<pos.count,"Colossus triangle index out of bounds.");
        }
        result.statistics.triangles[lod]=std::uint32_t(ids.count/3);
    }
    Colossus decode() const
    {
        require(document.at("asset").at("version")=="2.0" && !document.contains("extensionsRequired"),
            "Unsupported colossus glTF version or extensions.");
        const auto& extras=document.at("extras");
        require(extras.at("format")=="ENDURANCE.StoneColossus" && extras.at("units")=="metres" &&
            extras.at("upAxis")=="+Y" && extras.at("legJointIndexSpace")=="skin.joints" &&
            extras.at("legCount")==LegCount,"Not a laboratory colossus GLB recipe.");
        const auto version=integer(extras.at("generatorVersion"),GeneratorVersion,"Unsupported colossus generator version.");
        require(version>=3,"Unsupported legacy colossus recipe.");
        Colossus result; result.params=params(extras.at("params")); skeleton(result);
        result.boundsMin=glm::vec3((std::numeric_limits<float>::max)()); result.boundsMax=-result.boundsMin;
        const auto& nodes=document.at("nodes"); const auto& scenes=document.at("scenes");
        const auto& meshes=document.at("meshes"); const auto& lodScenes=extras.at("lodScenes");
        const auto& resolutions=extras.at("lodSamplesPerAxis");
        require(scenes.is_array() && scenes.size()==LodCount && meshes.is_array() && meshes.size()==LodCount &&
            lodScenes.is_array() && lodScenes.size()==LodCount && resolutions.is_array() && resolutions.size()==LodCount,
            "Expected all three colossus LODs.");
        std::unordered_set<std::size_t> usedScenes,usedMeshes;
        for(std::size_t lod=0;lod<LodCount;++lod)
        {
            const auto sceneID=index(lodScenes[lod],scenes); require(usedScenes.insert(sceneID).second,"Duplicate LOD scene.");
            const auto& sceneNodes=scenes[sceneID].at("nodes");
            require(sceneNodes.is_array() && sceneNodes.size()==2,"Invalid colossus LOD scene.");
            bool foundMesh=false,foundRoot=false;
            for(const auto& nodeID:sceneNodes)
            {
                const auto n=index(nodeID,nodes); const auto& node=nodes[n];
                if(node.contains("mesh"))
                {
                    require(!foundMesh && node.at("skin")==0 && node.at("extras").at("lod")==lod &&
                        !node.contains("matrix") && !node.contains("translation") && !node.contains("rotation") &&
                        !node.contains("scale") && !node.contains("children"),"Invalid colossus mesh node.");
                    const auto meshID=index(node.at("mesh"),meshes);
                    require(usedMeshes.insert(meshID).second,"LOD scenes share a mesh unexpectedly.");
                    mesh(result,lod,meshID); foundMesh=true;
                }
                else
                {
                    require(!foundRoot && n==index(document.at("skins")[0].at("skeleton"),nodes),"Invalid LOD root.");
                    foundRoot=true;
                }
            }
            require(foundMesh && foundRoot,"Incomplete colossus LOD scene.");
            result.statistics.resolutions[lod]=int(integer(resolutions[lod],512,"Invalid LOD field resolution."));
        }
        require(result.boundsMax.y>result.boundsMin.y,"Degenerate colossus bounds.");
        cancellation(cancel); return result;
    }
};
}

bool loadBakedColossus(const std::string& path,Colossus& output,std::string& error,const std::atomic_bool* cancel)
{
    try
    {
        cancellation(cancel);
        std::ifstream file(path,std::ios::binary|std::ios::ate);
        require(bool(file),"Cannot open baked colossus GLB.");
        const auto length=file.tellg();
        require(length>=28 && length<=std::streamoff(MaxFileBytes),"Invalid or oversized colossus GLB file.");
        file.seekg(0);
        std::array<std::uint8_t,12> header{}; read(file,header.data(),header.size(),cancel);
        if(std::memcmp(header.data(),"version http",12)==0)
            throw std::runtime_error("The baked colossus is a Git LFS pointer. Run git lfs pull to download stone_colossus.glb.");
        require(u32(header.data())==0x46546c67u && u32(header.data()+4)==2 && u32(header.data()+8)==std::uint32_t(length),
            "Invalid colossus GLB header or length.");
        std::array<std::uint8_t,8> chunk{}; read(file,chunk.data(),chunk.size(),cancel);
        const auto jsonLength=u32(chunk.data());
        require(u32(chunk.data()+4)==0x4e4f534au && jsonLength>0 && jsonLength<=MaxJsonBytes &&
            jsonLength%4==0 && std::size_t(jsonLength)<=std::size_t(length)-28,"Invalid colossus GLB JSON chunk.");
        std::string json(jsonLength,' '); read(file,json.data(),json.size(),cancel);
        Reader reader; reader.cancel=cancel; reader.document=Json::parse(json);
        read(file,chunk.data(),chunk.size(),cancel); const auto binaryLength=u32(chunk.data());
        require(u32(chunk.data()+4)==0x004e4942u && binaryLength%4==0 &&
            std::size_t(binaryLength)==std::size_t(length)-28-jsonLength,"Invalid colossus GLB binary chunk.");
        const auto& buffers=reader.document.at("buffers");
        require(buffers.is_array() && buffers.size()==1 && !buffers[0].contains("uri"),"Expected one embedded colossus buffer.");
        const auto usedBytes=integer(buffers[0].at("byteLength"),binaryLength,"Invalid embedded buffer length.");
        require(binaryLength-usedBytes<4,"Invalid GLB binary padding.");
        reader.binary.resize(binaryLength); read(file,reader.binary.data(),reader.binary.size(),cancel);
        reader.binary.resize(usedBytes);
        auto result=reader.decode(); output=std::move(result); error.clear(); return true;
    }
    catch(const std::exception& exception) { error=exception.what(); return false; }
}
}
