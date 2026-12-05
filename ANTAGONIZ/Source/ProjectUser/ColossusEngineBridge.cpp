#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ColossusEngineBridge.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <exception>
#include <utility>

namespace EnduranceColossus
{
namespace
{
bool finite(float value)
{
    // The engine enables fast-math in Release. Inspect IEEE bits so invalid
    // inputs remain rejected even when the compiler assumes finite arithmetic.
    static_assert(sizeof(float)==sizeof(std::uint32_t),"32-bit float required");
    std::uint32_t bits=0;
    std::memcpy(&bits,&value,sizeof(bits));
    return (bits&0x7f800000u)!=0x7f800000u;
}
bool finite(const glm::mat4& matrix)
{
    for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        if(!finite(matrix[c][r])) return false;
    return true;
}
bool identity(const glm::mat4& matrix)
{
    if(!finite(matrix)) return false;
    for(int c=0;c<4;++c) for(int r=0;r<4;++r)
        if(std::abs(matrix[c][r]-(c==r?1.0f:0.0f))>0.0002f) return false;
    return true;
}
bool packInfluences(const Vertex& source,std::size_t boneCount,glm::vec3& packed)
{
    double sum=0.0;
    std::uint32_t indices=0;
    for(unsigned i=0;i<4;++i)
    {
        if(source.joints[i]>=boneCount || source.joints[i]>255 ||
            !finite(source.weights[i]) || source.weights[i]<0.0f) return false;
        sum+=double(source.weights[i]);
        indices|=std::uint32_t(source.joints[i])<<(8u*i);
    }
    if(sum<=0.0) return false;
    std::array<std::uint32_t,4> weights{};
    std::array<double,4> remainders{};
    std::uint32_t total=0;
    for(unsigned i=0;i<4;++i)
    {
        const double exact=(double(source.weights[i])/sum)*65535.0;
        weights[i]=static_cast<std::uint32_t>(exact);
        remainders[i]=exact-double(weights[i]);
        total+=weights[i];
    }
    // Largest remainder quantization preserves sum==65535 exactly, including
    // equally weighted joints and influences too small to retain one unit.
    std::array<unsigned,4> order{{0,1,2,3}};
    std::sort(order.begin(),order.end(),[&](unsigned a,unsigned b) {
        return remainders[a]!=remainders[b] ? remainders[a]>remainders[b] : a<b;
    });
    if(total>65535 || 65535-total>4) return false;
    for(unsigned i=0;total<65535;++i,++total) ++weights[order[i]];
    const std::uint32_t pairs[3]={indices,weights[0]|(weights[1]<<16u),
        weights[2]|(weights[3]<<16u)};
    for(unsigned i=0;i<3;++i) std::memcpy(&packed[i],&pairs[i],sizeof(float));
    return true;
}
bool convertVertex(const Vertex& source,std::size_t boneCount,::Vertex& output)
{
    for(int i=0;i<3;++i)
        if(!finite(source.position[i]) || !finite(source.normal[i])) return false;
    if(!finite(source.uv.x) || !finite(source.uv.y)) return false;
    const double nx=source.normal.x,ny=source.normal.y,nz=source.normal.z;
    const double length=std::sqrt(nx*nx+ny*ny+nz*nz);
    if(length<1.e-12) return false;
    output.pos=source.position;
    output.normal={float(nx/length),float(ny/length),float(nz/length)};
    // Generated UVs are used only for coarse planar export. Provide a stable
    // orthogonal frame; future triplanar rock materials need no UV tangent map.
    const glm::vec3 axis=std::abs(output.normal.y)<0.9f
        ? glm::vec3(0,1,0) : glm::vec3(1,0,0);
    output.tangents=glm::normalize(glm::cross(axis,output.normal));
    output.texCoord=source.uv;
    return packInfluences(source,boneCount,output.color);
}
}

bool makeEngineAsset(const Colossus& source,EngineAsset& output,std::string& error)
{
    const auto fail=[&](const char* reason) { error=reason; return false; };
    if(source.cancelled) return fail("Cannot convert a cancelled colossus.");
    if(source.bones.empty() || source.bones.size()>256)
        return fail("The engine skin layout requires between 1 and 256 bones.");
    try
    {
        EngineAsset converted;
        auto& skeleton=converted.skeleton;
        skeleton.bones.reserve(source.bones.size());
        std::vector<std::string> paths;
        paths.reserve(source.bones.size());
        for(std::size_t i=0;i<source.bones.size();++i)
        {
            const auto& input=source.bones[i];
            if((i==0 && input.parent!=-1) ||
                (i>0 && (input.parent<0 || std::size_t(input.parent)>=i)) ||
                input.name.empty() || skeleton.nameToID.count(input.name) ||
                input.name.find('/')!=std::string::npos ||
                !finite(input.restLocal) || !finite(input.inverseBind))
                return fail("Invalid colossus bone hierarchy, name or bind matrix.");
            ::Bone bone;
            bone.idGlobal=static_cast<std::uint16_t>(i);
            bone.parent=static_cast<std::int16_t>(input.parent);
            bone.name=input.name;
            bone.bindPose=input.parent<0 ? input.restLocal :
                skeleton.bones[input.parent].bindPose*input.restLocal;
            bone.inverseBindPose=input.inverseBind;
            if(!identity(bone.bindPose*bone.inverseBindPose))
                return fail("Colossus inverse bind matrices do not match the rest hierarchy.");
            bone.worldPoseObj=bone.bindPose;
            bone.worldPoseCluster=bone.bindPose;
            paths.push_back(input.parent<0 ? input.name : paths[input.parent]+"/"+input.name);
            skeleton.pathToID.emplace(paths.back(),bone.idGlobal);
            skeleton.nameToID.emplace(bone.name,bone.idGlobal);
            skeleton.bones.push_back(std::move(bone));
        }
        for(std::size_t lod=0;lod<LodCount;++lod)
        {
            const auto& input=source.lods[lod];
            auto& mesh=converted.lods[lod];
            if(input.vertices.empty() || input.indices.empty() || input.indices.size()%3)
                return fail("Each colossus LOD must contain a triangle mesh.");
            mesh.vertices.resize(input.vertices.size());
            for(std::size_t i=0;i<input.vertices.size();++i)
                if(!convertVertex(input.vertices[i],source.bones.size(),mesh.vertices[i]))
                    return fail("Invalid colossus vertex, bone index or skin weights.");
            for(auto index:input.indices)
                if(index>=input.vertices.size()) return fail("Colossus mesh index out of bounds.");
            mesh.indices=input.indices;
        }
        output=std::move(converted);
        error.clear();
        return true;
    }
    catch(const std::exception& exception)
    {
        error=exception.what();
        return false;
    }
}
}
