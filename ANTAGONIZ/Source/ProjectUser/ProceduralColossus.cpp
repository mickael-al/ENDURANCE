#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ProceduralColossus.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <glm/gtc/matrix_transform.hpp>

namespace EnduranceColossus
{
namespace
{
using V=glm::vec3;
constexpr float Pi=3.14159265358979323846f;
constexpr std::uint32_t Invalid=std::numeric_limits<std::uint32_t>::max();
// CPU storage is bounded independently of a driver's SSBO limits. The GPU
// backend also checks its exact count before downloading an extraction.
constexpr std::size_t MaximumSoupVertices=30000000;

bool finite(float value)
{
    std::uint32_t bits=0;
    std::memcpy(&bits,&value,sizeof(bits));
    return (bits&0x7f800000u)!=0x7f800000u;
}
bool finite(const V& value)
{ return finite(value.x) && finite(value.y) && finite(value.z); }
float safe(float value,float fallback,float minimum,float maximum)
{ return std::clamp(finite(value)?value:fallback,minimum,maximum); }
bool cancelled(const std::atomic_bool* token)
{ return token && token->load(std::memory_order_relaxed); }
float smooth(float minimum,float maximum,float value)
{
    const float t=std::clamp((value-minimum)/(maximum-minimum),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
V unpackNormal(std::uint32_t packed)
{
    // GLSL packSnorm2x16 stores the octahedral projection. Sign extension does
    // not depend on implementation-defined uint16 -> int16 conversions.
    const auto signed16=[](std::uint32_t value) {
        return value>=32768u?int(value)-65536:int(value);
    };
    const float x=std::max(-1.0f,float(signed16(packed&65535u))/32767.0f);
    const float y=std::max(-1.0f,float(signed16(packed>>16u))/32767.0f);
    V n(x,y,1.0f-std::abs(x)-std::abs(y));
    if(n.z<0)
    {
        const float ox=n.x;
        n.x=(1.0f-std::abs(n.y))*(ox>=0?1.0f:-1.0f);
        n.y=(1.0f-std::abs(ox))*(n.y>=0?1.0f:-1.0f);
    }
    return glm::normalize(n);
}
float segmentDistanceSquared(V p,V a,V b)
{
    const V ab=b-a;
    const float t=std::clamp(glm::dot(p-a,ab)/std::max(glm::dot(ab,ab),1e-12f),0.0f,1.0f);
    const V delta=p-(a+ab*t);
    return glm::dot(delta,delta);
}
void skin(Vertex& vertex,const Params& params,const Layout& layout)
{
    const V p=vertex.position;
    std::size_t nearest=0;
    float distance2=std::numeric_limits<float>::max();
    for(std::size_t i=0;i<LegCount;++i)
    {
        const auto& leg=layout.legs[i];
        const float d=std::min(segmentDistanceSquared(p,leg.hip,leg.knee),
            std::min(segmentDistanceSquared(p,leg.knee,leg.ankle),
                     segmentDistanceSquared(p,leg.ankle,leg.sole)));
        if(d<distance2) { nearest=i; distance2=d; }
    }
    const auto& leg=layout.legs[nearest];
    // Broad stone soles reach farther from the ankle/sole centreline than the
    // shin. Keep their entire perimeter with the moving limb, while retaining
    // the narrower distance transition at the mountain's recessed roots.
    const float ankleRegion=1.0f-smooth(leg.ankle.y,leg.ankle.y+params.baseRadius*.13f,p.y);
    // The octagonal sole corners reach 1.664 thicknesses, beyond its 1.564
    // axis extent. Include that diagonal support and a small sampling margin.
    const float fullLimbRadius=params.legThickness*glm::mix(1.35f,1.75f,ankleRegion);
    const float limb=(1.0f-smooth(leg.hip.y-params.legThickness*.9f,
                                leg.hip.y+params.legThickness*.25f,p.y))*
                     (1.0f-smooth(fullLimbRadius,
                                  params.legThickness*2.0f,std::sqrt(distance2)));
    const float foot=1.0f-smooth(leg.ankle.y-params.baseRadius*.015f,
                               leg.ankle.y+params.baseRadius*.13f,p.y);
    const float upper=smooth(leg.knee.y-params.legHeight*.14f,
                             leg.knee.y+params.legHeight*.14f,p.y);
    const auto first=std::uint16_t(2+nearest*3);
    vertex.joints={{1,first,std::uint16_t(first+1),std::uint16_t(first+2)}};
    vertex.weights={1.0f-limb,limb*(1.0f-foot)*upper,
                    limb*(1.0f-foot)*(1.0f-upper),limb*foot};
    vertex.weights/=vertex.weights.x+vertex.weights.y+vertex.weights.z+vertex.weights.w;
}
glm::vec4 color(V p,const Params& params)
{
    // Low-frequency mineral variation is deliberately independent of normals
    // and illumination. The geometric high-frequency detail is already in the
    // GPU density, rather than recalculated as another CPU volume.
    const float seed=float(params.seed&65535u)*.013f;
    const float layers=std::sin((p.y+.06f*std::sin(p.x*3.1f+p.z*2.3f))*
                               (22.0f*params.strataScale)+seed);
    const float patches=std::sin(p.x*3.7f+seed)*std::sin(p.z*4.3f-seed*.7f);
    const float mix=std::clamp(.64f+.12f*layers+.13f*patches,0.0f,1.0f);
    return glm::vec4(glm::mix(params.rockLow,params.rockHigh,mix),1.0f);
}

// A small union-find is sufficient to remove disconnected sampling islands.
// This is an asset cleanup step; it never creates or samples an isosurface.
void keepBody(Mesh& mesh,const std::atomic_bool* token)
{
    std::vector<std::uint32_t> parent(mesh.vertices.size());
    std::iota(parent.begin(),parent.end(),0u);
    const auto root=[&](std::uint32_t index) {
        while(parent[index]!=index)
        {
            parent[index]=parent[parent[index]];
            index=parent[index];
        }
        return index;
    };
    for(std::size_t i=0;i<mesh.indices.size();i+=3)
    {
        if((i&4095u)==0 && cancelled(token)) return;
        const auto a=root(mesh.indices[i]),b=root(mesh.indices[i+1]),c=root(mesh.indices[i+2]);
        parent[a]=b;
        parent[root(b)]=root(c);
    }
    std::vector<std::uint32_t> count(parent.size(),0);
    for(std::size_t i=0;i<mesh.indices.size();i+=3)
    {
        if((i&4095u)==0 && cancelled(token)) return;
        ++count[root(mesh.indices[i])];
    }
    if(count.empty()) return;
    const auto largest=std::uint32_t(std::max_element(count.begin(),count.end())-count.begin());
    const auto triangleCount=count[largest];
    if(!triangleCount) return;
    // Compact the retained component so vertices belonging only to discarded
    // islands cannot affect normalization or remain in the exported skin.
    std::vector<std::uint32_t> remap(parent.size(),Invalid);
    std::vector<Vertex> vertices;
    vertices.reserve(std::min(mesh.vertices.size(),std::size_t(triangleCount)*3));
    std::size_t output=0;
    for(std::size_t i=0;i<mesh.indices.size();i+=3)
    {
        if((i&4095u)==0 && cancelled(token)) return;
        if(root(mesh.indices[i])!=largest) continue;
        for(int corner=0;corner<3;++corner)
        {
            const auto old=mesh.indices[i+corner];
            auto& target=remap[old];
            if(target==Invalid)
            {
                target=std::uint32_t(vertices.size());
                vertices.push_back(mesh.vertices[old]);
            }
            mesh.indices[output++]=target;
        }
    }
    mesh.indices.resize(output);
    mesh.vertices.swap(vertices);
}
Mesh indexed(RawLod& raw,const Params& params,const Layout& layout,const std::atomic_bool* token)
{
    if(raw.resolution<8 || raw.resolution>512 || raw.vertices.empty() ||
       raw.vertices.size()%3 || raw.vertices.size()>MaximumSoupVertices)
        throw std::runtime_error("Invalid GPU colossus surface dimensions or vertex count.");
    Mesh mesh;
    mesh.indices.reserve(raw.vertices.size());
    mesh.vertices.reserve(raw.vertices.size()/4);
    std::unordered_map<std::uint32_t,std::uint32_t> edges;
    edges.reserve(raw.vertices.size()/4);
    const std::uint64_t maximumKey=std::uint64_t(raw.resolution)*raw.resolution*raw.resolution*3;
    const float extent=glm::length(layout.boundsMax-layout.boundsMin);
    const float tolerance=std::max(1e-7f,extent/float(raw.resolution)*.001f);
    const float tolerance2=tolerance*tolerance;
    for(std::size_t triangle=0;triangle<raw.vertices.size();triangle+=3)
    {
        if((triangle&4095u)==0 && cancelled(token)) return {};
        std::uint32_t indices[3];
        for(unsigned corner=0;corner<3;++corner)
        {
            const auto& source=raw.vertices[triangle+corner];
            const V position(source.x,source.y,source.z);
            if(!finite(position) || source.edgeKey>=maximumKey)
                throw std::runtime_error("Invalid GPU colossus vertex or canonical edge key.");
            auto found=edges.find(source.edgeKey);
            if(found==edges.end())
            {
                Vertex vertex;
                vertex.position=position;
                vertex.normal=unpackNormal(source.normalOct);
                vertex.color=color(position,params);
                vertex.uv={position.x/params.baseRadius,position.z/params.baseRadius};
                skin(vertex,params,layout);
                indices[corner]=std::uint32_t(mesh.vertices.size());
                edges.emplace(source.edgeKey,indices[corner]);
                mesh.vertices.push_back(vertex);
            }
            else
            {
                indices[corner]=found->second;
                const V difference=position-mesh.vertices[found->second].position;
                if(glm::dot(difference,difference)>tolerance2)
                    throw std::runtime_error("Shared GPU marching-cubes edge has inconsistent positions.");
            }
        }
        if(indices[0]==indices[1] || indices[0]==indices[2] || indices[1]==indices[2])
            throw std::runtime_error("GPU marching cubes emitted a triangle with repeated edge keys.");
        const glm::dvec3 a(mesh.vertices[indices[0]].position),b(mesh.vertices[indices[1]].position),
                         c(mesh.vertices[indices[2]].position);
        const glm::dvec3 cross=glm::cross(b-a,c-a);
        // A 512^3 crossing can lie extremely close to a grid corner. Its tiny
        // but nonzero triangle is still essential to a closed surface; an
        // absolute area threshold punches holes. Double arithmetic preserves
        // every representable face. A genuinely collapsed face is an error,
        // never a reason to silently publish a punctured asset.
        if(glm::dot(cross,cross)==0.0)
            throw std::runtime_error("GPU marching cubes emitted a collapsed triangle.");
        mesh.indices.insert(mesh.indices.end(),std::begin(indices),std::end(indices));
    }
    // Release the large triangle soup before connected-component scratch and
    // before processing the next LOD. GPU buffers are already retired.
    std::vector<SurfaceVertex>().swap(raw.vertices);
    edges.clear(); edges.rehash(0);
    keepBody(mesh,token);
    if(mesh.indices.empty()) throw std::runtime_error("GPU marching cubes produced no usable colossus body.");
    return mesh;
}
void makeRig(Colossus& result,const Layout& layout,float scale,float floor)
{
    std::array<V,2+LegCount*3> globals{};
    globals[0]={0,0,0};
    globals[1]={0,result.params.legHeight+result.params.baseThickness*.5f,0};
    for(std::size_t i=0;i<LegCount;++i)
    {
        globals[2+i*3]=layout.legs[i].hip;
        globals[3+i*3]=layout.legs[i].knee;
        globals[4+i*3]=layout.legs[i].ankle;
    }
    for(auto& position:globals) position=(position-V(0,floor,0))*scale;
    const auto add=[&](std::string name,int parent,std::size_t index) {
        Bone bone;
        bone.name=std::move(name); bone.parent=parent;
        const V local=parent<0?globals[index]:globals[index]-globals[std::size_t(parent)];
        bone.restLocal=glm::translate(glm::mat4(1),local);
        bone.inverseBind=glm::translate(glm::mat4(1),-globals[index]);
        result.bones.push_back(std::move(bone));
    };
    result.bones.reserve(globals.size());
    add("Root",-1,0); add("Massif",0,1);
    for(std::size_t i=0;i<LegCount;++i)
    {
        const auto first=std::uint16_t(2+i*3);
        const std::string name="Leg_"+std::to_string(i+1);
        add(name+"_Upper",1,first);
        add(name+"_Lower",first,first+1);
        add(name+"_Foot",first+1,first+2);
        auto& chain=result.legs[i];
        chain.joints={{first,std::uint16_t(first+1),std::uint16_t(first+2)}};
        chain.pole=(layout.legs[i].pole-V(0,floor,0))*scale;
        chain.footOffset=(layout.legs[i].sole-layout.legs[i].ankle)*scale;
    }
}
}

Params sanitize(Params p)
{
    const Params defaults;
    p.height=safe(p.height,defaults.height,.05f,10000.0f);
    p.resolution=std::clamp(p.resolution,64,512);
    p.baseRadius=safe(p.baseRadius,defaults.baseRadius,.75f,1.50f);
    p.mountainHeight=safe(p.mountainHeight,defaults.mountainHeight,.45f,1.40f);
    p.baseThickness=safe(p.baseThickness,defaults.baseThickness,.12f,.32f);
    p.legHeight=safe(p.legHeight,defaults.legHeight,.30f,.85f);
    p.legInset=safe(p.legInset,defaults.legInset,.24f,.45f);
    p.legSplay=safe(p.legSplay,defaults.legSplay,.08f,.32f);
    // Upper roots are at most 1.3 radii wide: reserve an actual rim of mountain
    // outside every attachment, including narrow bodies and thick leg settings.
    const float maximumThickness=std::min(.22f,p.baseRadius*(p.legInset-.06f)/1.3f);
    p.legThickness=safe(p.legThickness,defaults.legThickness,.06f*p.baseRadius,maximumThickness);
    p.strataScale=safe(p.strataScale,defaults.strataScale,.6f,2.0f);
    p.fractureStrength=safe(p.fractureStrength,defaults.fractureStrength,0,1.5f);
    p.erosionStrength=safe(p.erosionStrength,defaults.erosionStrength,0,1.5f);
    p.detailStrength=safe(p.detailStrength,defaults.detailStrength,0,1.5f);
    p.noiseOctaves=std::clamp(p.noiseOctaves,3,8);
    for(int i=0;i<3;++i)
    {
        p.rockLow[i]=safe(p.rockLow[i],defaults.rockLow[i],0,1);
        p.rockHigh[i]=safe(p.rockHigh[i],defaults.rockHigh[i],0,1);
    }
    return p;
}

Layout makeLayout(const Params& parameters)
{
    const auto p=sanitize(parameters);
    Layout result;
    const float hipRadius=p.baseRadius*(1.0f-p.legInset);
    const float soleRadius=p.baseRadius*(1.0f+p.legSplay);
    for(std::size_t i=0;i<LegCount;++i)
    {
        const float angle=(.5f+float(i))*Pi/3.0f;
        const V direction(std::sin(angle),0,std::cos(angle));
        auto& leg=result.legs[i];
        leg.hip=direction*hipRadius+V(0,p.legHeight+.05f*p.baseRadius,0);
        leg.ankle=direction*soleRadius+V(0,std::min(.08f*p.baseRadius,.20f*p.legHeight),0);
        // The bind knee already bends toward its IK pole. A straight or
        // oppositely bent rest chain would snap on the first target update.
        leg.knee=(leg.hip+leg.ankle)*.5f+direction*(.10f*p.baseRadius);
        leg.sole=direction*soleRadius;
        leg.pole=leg.knee+direction*(.65f*p.baseRadius);
    }
    const float radius=soleRadius+1.6f*p.legThickness+.10f*p.baseRadius;
    result.boundsMin={-radius,-.12f*p.baseRadius,-radius};
    result.boundsMax={radius,p.legHeight+p.baseThickness+p.mountainHeight*1.5f+.18f*p.baseRadius,radius};
    return result;
}

Colossus buildColossus(GpuSurface&& surface,const std::atomic_bool* token)
{
    const auto started=std::chrono::steady_clock::now();
    Colossus result;
    result.params=sanitize(surface.params);
    result.statistics=surface.statistics;
    const auto abort=[&]() {
        Colossus empty; empty.params=result.params; empty.cancelled=true;
        return empty;
    };
    if(cancelled(token)) return abort();
    const auto& layout=surface.layout;
    if(!finite(layout.boundsMin) || !finite(layout.boundsMax) ||
       glm::any(glm::lessThanEqual(layout.boundsMax,layout.boundsMin)))
        throw std::runtime_error("Invalid GPU colossus layout bounds.");
    for(const auto& leg:layout.legs)
        if(!finite(leg.hip) || !finite(leg.knee) || !finite(leg.ankle) || !finite(leg.sole) || !finite(leg.pole))
            throw std::runtime_error("Invalid GPU colossus leg layout.");
    for(std::size_t lod=0;lod<LodCount;++lod)
    {
        if(cancelled(token)) return abort();
        result.statistics.resolutions[lod]=surface.lods[lod].resolution;
        result.lods[lod]=indexed(surface.lods[lod],result.params,layout,token);
        if(cancelled(token)) return abort();
        result.statistics.triangles[lod]=std::uint32_t(result.lods[lod].indices.size()/3);
    }
    V low(std::numeric_limits<float>::max()),high(-std::numeric_limits<float>::max());
    for(const auto& mesh:result.lods) for(const auto& vertex:mesh.vertices)
    { low=glm::min(low,vertex.position); high=glm::max(high,vertex.position); }
    if(!finite(low) || !finite(high) || high.y-low.y<1e-7f)
        throw std::runtime_error("GPU colossus body has an invalid height.");
    // One transformation preserves shared anchors across all independently
    // extracted LODs; the authoring height never affects noise or topology.
    const float scale=result.params.height/(high.y-low.y),floor=low.y;
    result.boundsMin=V(std::numeric_limits<float>::max());
    result.boundsMax=V(-std::numeric_limits<float>::max());
    for(auto& mesh:result.lods) for(std::size_t i=0;i<mesh.vertices.size();++i)
    {
        if((i&4095u)==0 && cancelled(token)) return abort();
        auto& position=mesh.vertices[i].position;
        position=(position-V(0,floor,0))*scale;
        result.boundsMin=glm::min(result.boundsMin,position);
        result.boundsMax=glm::max(result.boundsMax,position);
    }
    makeRig(result,layout,scale,floor);
    result.statistics.generationMilliseconds+=std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-started).count();
    return result;
}
}
