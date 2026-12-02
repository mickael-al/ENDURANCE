#include "ColossusEngineBridge.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
using namespace EnduranceColossus;
void require(bool condition,const char* message)
{ if(!condition) throw std::runtime_error(message); }
std::array<std::uint32_t,3> packed(const ::Vertex& vertex)
{
    std::array<std::uint32_t,3> result{};
    for(unsigned i=0;i<3;++i) std::memcpy(&result[i],&vertex.color[i],4);
    return result;
}
std::array<unsigned,4> weights(const ::Vertex& vertex)
{
    const auto value=packed(vertex);
    return {{value[1]&65535u,value[1]>>16,value[2]&65535u,value[2]>>16}};
}
Colossus fixture(unsigned boneCount=4)
{
    Colossus source;
    glm::mat4 global(1);
    for(unsigned i=0;i<boneCount;++i)
    {
        EnduranceColossus::Bone bone;
        bone.name="joint"+std::to_string(i);
        bone.parent=int(i)-1;
        bone.restLocal=glm::translate(glm::mat4(1),glm::vec3(0,i?0.25f:0.0f,0));
        global*=bone.restLocal;
        bone.inverseBind=glm::inverse(global);
        source.bones.push_back(bone);
    }
    for(auto& lod:source.lods)
    {
        for(unsigned i=0;i<3;++i)
        {
            EnduranceColossus::Vertex vertex;
            vertex.position={i==1?0.3f:0.0f,0.0f,i==2?0.3f:0.0f};
            vertex.color={0.3f,0.2f,0.1f,1.0f};
            vertex.joints={{0,1,2,3}};
            vertex.weights={0.1f,0.2f,0.3f,0.4f};
            lod.vertices.push_back(vertex);
        }
        lod.indices={0,2,1};
    }
    return source;
}
void checkConversion()
{
    auto source=fixture();
    source.lods[1].vertices[1].weights*=100.0f;
    EngineAsset output;
    std::string error="old error";
    require(makeEngineAsset(source,output,error),error.c_str());
    require(error.empty(),"Success did not clear previous error.");
    require(output.skeleton.bones.size()==4,"Bone count mismatch.");
    require(output.skeleton.nameToID.at("joint3")==3 &&
        output.skeleton.pathToID.at("joint0/joint1/joint2/joint3")==3,"Bone lookup missing.");
    for(unsigned l=0;l<LodCount;++l)
    {
        require(output.lods[l].indices==source.lods[l].indices,"Mesh indices changed.");
        for(unsigned i=0;i<3;++i)
        {
            const auto& vertex=output.lods[l].vertices[i];
            const auto words=packed(vertex);
            const auto w=weights(vertex);
            require(w[0]+w[1]+w[2]+w[3]==65535u,"Quantized weights do not sum exactly to one.");
            require(words[0]==0x03020100u,"Skin indices not packed in engine order.");
            const auto expected=glm::vec4(0.1f,0.2f,0.3f,0.4f);
            glm::vec4 skinned(0);
            for(unsigned j=0;j<4;++j)
            {
                require(std::abs(float(w[j])/65535.0f-expected[j])<=1.1f/65535.0f,
                    "Largest remainder quantization exceeds one unit.");
                const auto& bone=output.skeleton.bones[j];
                skinned+=(bone.bindPose*bone.inverseBindPose*glm::vec4(vertex.pos,1))*(float(w[j])/65535.0f);
            }
            require(glm::length(glm::vec3(skinned)-source.lods[l].vertices[i].position)<1.e-6f,
                "Engine rest skinning moves generated vertices.");
            require(std::abs(glm::dot(vertex.normal,vertex.tangents))<1.e-5f &&
                std::abs(glm::length(vertex.tangents)-1)<1.e-5f,"Invalid generated tangent frame.");
        }
    }
    // The highest valid ID produces a NaN bit pattern in color.x: that packed
    // float is data, and must not be rejected or arithmetically rewritten.
    source=fixture(256);
    for(auto& lod:source.lods) for(auto& v:lod.vertices)
    { v.joints={{255,255,255,255}}; v.weights=glm::vec4(1.0f); }
    require(makeEngineAsset(source,output,error),error.c_str());
    const auto words=packed(output.lods[0].vertices[0]);
    require(words[0]==0xffffffffu,"NaN-valued packed skin ID bits were corrupted.");
    const auto w=weights(output.lods[0].vertices[0]);
    require(w[0]+w[1]+w[2]+w[3]==65535 && w[0]==16384 && w[3]==16383,
        "Equal-weight tie breaking is not stable.");
}
void checkRejection()
{
    EngineAsset output;
    std::string error;
    require(makeEngineAsset(fixture(),output,error),"Fixture rejected.");
    output.lods[0].vertices[0].pos={9,8,7};
    const auto rejected=[&](const Colossus& source)
    {
        require(!makeEngineAsset(source,output,error),"Invalid source accepted.");
        require(!error.empty(),"Failure did not report a reason.");
        require(output.skeleton.bones.size()==4 && output.lods[0].vertices[0].pos==glm::vec3(9,8,7),
            "Failed conversion changed the caller's previous asset.");
    };
    auto source=fixture(); source.cancelled=true; rejected(source);
    source=fixture(); source.bones.clear(); rejected(source);
    source=fixture(257); rejected(source);
    source=fixture(); source.bones[2].parent=2; rejected(source);
    source=fixture(); source.bones[2].name="joint1"; rejected(source);
    source=fixture(); source.bones[1].inverseBind=glm::mat4(0); rejected(source);
    source=fixture(); source.bones[0].restLocal[0][0]=std::numeric_limits<float>::quiet_NaN(); rejected(source);
    source=fixture(); source.lods[2].indices[1]=100; rejected(source);
    source=fixture(); source.lods[1].indices.clear(); rejected(source);
    source=fixture(); source.lods[0].vertices[0].joints[3]=4; rejected(source);
    source=fixture(); source.lods[0].vertices[0].weights=glm::vec4(0); rejected(source);
    source=fixture(); source.lods[0].vertices[0].weights[0]=-0.1f; rejected(source);
    source=fixture(); source.lods[0].vertices[0].weights[0]=std::numeric_limits<float>::quiet_NaN(); rejected(source);
    source=fixture(); source.lods[0].vertices[0].position.x=std::numeric_limits<float>::infinity(); rejected(source);
    source=fixture(); source.lods[0].vertices[0].normal=glm::vec3(0); rejected(source);
    // Finite weights can overflow a float sum. Double accumulation handles it.
    source=fixture();
    source.lods[0].vertices[0].weights=glm::vec4(std::numeric_limits<float>::max());
    require(makeEngineAsset(source,output,error),"Large finite weights were not normalized safely.");
}
}
int main()
{
    try { checkConversion(); checkRejection(); }
    catch(const std::exception& e) { std::cerr<<"FAIL: "<<e.what()<<'\n'; return 1; }
    std::cout<<"PASS colossus engine bridge: hierarchy, packed influences, rest pose, validation\n";
}
