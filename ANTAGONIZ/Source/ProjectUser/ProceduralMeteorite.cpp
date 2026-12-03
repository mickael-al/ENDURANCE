#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ProceduralMeteorite.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace EnduranceMeteorite
{
namespace
{
bool finite(float v)
{
    std::uint32_t b; std::memcpy(&b,&v,sizeof b);
    return (b&0x7f800000u)!=0x7f800000u;
}
float bound(float v,float fallback,float low,float high)
{ return finite(v)?std::clamp(v,low,high):fallback; }
std::uint32_t hash(std::uint32_t x)
{ x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; return x^(x>>16); }
float unit(std::uint32_t x) { return float(hash(x)>>8)*(1.0f/16777216.0f); }
float smooth(float x) { x=std::clamp(x,0.0f,1.0f);return x*x*(3-2*x); }
float lerp(float a,float b,float t) { return a+(b-a)*t; }
float noise(glm::vec3 p,std::uint32_t seed)
{
    const glm::ivec3 cell(glm::floor(p)); const glm::vec3 f=p-glm::floor(p);
    const glm::vec3 u=f*f*f*(f*(f*6.0f-15.0f)+10.0f);
    float corners[8];
    for(int z=0;z<2;++z) for(int y=0;y<2;++y) for(int x=0;x<2;++x)
        corners[x+2*y+4*z]=2*unit(seed ^ std::uint32_t(cell.x+x)*0x9e3779b9u ^
            std::uint32_t(cell.y+y)*0x85ebca6bu ^ std::uint32_t(cell.z+z)*0xc2b2ae35u)-1;
    return lerp(lerp(lerp(corners[0],corners[1],u.x),lerp(corners[2],corners[3],u.x),u.y),
        lerp(lerp(corners[4],corners[5],u.x),lerp(corners[6],corners[7],u.x),u.y),u.z);
}
float fbm(glm::vec3 p,std::uint32_t seed,int octaves)
{
    float result=0,amplitude=.55f,total=0;
    for(int i=0;i<octaves;++i)
    {
        result+=amplitude*noise(p,seed+unsigned(i)*31337u);total+=amplitude;
        // Rotate/permutate the next octave to avoid aligned lattice features.
        p=glm::vec3(p.y*.8f+p.z*.6f,p.z*.8f-p.y*.6f,p.x)*2.07f+glm::vec3(3.1f,5.7f,1.9f);
        amplitude*=.42f;
    }
    return result/total;
}
glm::vec3 direction(std::uint32_t seed)
{
    const float z=unit(seed)*2-1,phi=unit(seed+379u)*6.28318530718f;
    const float r=std::sqrt(std::max(0.0f,1-z*z));
    return {r*std::cos(phi),z,r*std::sin(phi)};
}
struct Crater { glm::vec3 axis; float width,depth; };
struct Plane { glm::vec3 normal; float distance; };
struct Sample { float radius,material; };
struct Field
{
    Params p;
    glm::vec3 axes,oldFace;
    std::array<Plane,9> planes;
    std::vector<Crater> craters;
    explicit Field(Params parameters):p(parameters)
    {
        axes={p.elongation,.82f+unit(p.seed+11)*.19f,.86f+unit(p.seed+29)*.2f};
        oldFace=direction(p.seed+237);
        for(unsigned i=0;i<planes.size();++i)
        {
            // Deliberately larger cuts on the opposite side of the old crust.
            const auto normal=direction(p.seed+811+i*197);
            const float crust=glm::dot(normal,oldFace)*.5f+.5f;
            const float cut=lerp(.42f,.80f,crust)+unit(p.seed+i*91)*.08f;
            planes[i]={normal,lerp(1.8f,cut,std::sqrt(p.fractureStrength))};
        }
        craters.reserve(unsigned(p.craterCount));
        for(int i=0;i<p.craterCount;++i)
        {
            auto axis=direction(p.seed+5791+unsigned(i)*977);
            if(glm::dot(axis,oldFace)<-.15f) axis=-axis;
            const float width=lerp(.08f,.30f,unit(p.seed+unsigned(i)*1231+88));
            craters.push_back({axis,width,lerp(.55f,1.15f,unit(p.seed+unsigned(i)*773+12))});
        }
    }
    Sample sample(const glm::vec3& d) const
    {
        const float macro=fbm(d*2.7f+glm::vec3(1.7f),p.seed,3);
        const float ridges=1.0f-std::abs(noise(d*9.0f,p.seed+251));
        const float erosion=fbm(d*7.0f+glm::vec3(macro*1.6f),p.seed+739,p.noiseOctaves);
        float radius=1.0f/glm::length(d/axes);
        radius*=1.0f+macro*.30f+p.erosionStrength*(erosion+.25f*ridges);
        float craterShade=0;
        for(const auto& c:craters)
        {
            const float distance=glm::length(d-c.axis)/c.width;
            if(distance>1.3f) continue;
            const float bowl=1.0f-smooth(distance);
            const float rim=std::exp(-std::pow((distance-.96f)*9.0f,2.0f));
            radius+=p.craterStrength*c.width*c.depth*(-bowl*.85f+rim*.22f);
            craterShade=std::max(craterShade,bowl*.18f);
        }
        float clipped=radius;
        const float faceDetail=p.erosionStrength*.10f*fbm(d*7.0f,p.seed+1237,3);
        for(const auto& plane:planes)
        {
            const float denominator=glm::dot(d,plane.normal);
            if(denominator>.001f)
            {
                // Coarse broken planes keep a recognisable rock silhouette;
                // fracture-face erosion adds small chips without melting it.
                clipped=std::min(clipped,(plane.distance+faceDetail)/denominator);
            }
        }
        const float fracture=smooth((radius-clipped)*18.0f);
        const float grain=noise(d*105.0f,p.seed+1951);
        const float material=std::clamp(.47f+macro*.25f+erosion*.15f+grain*.035f+
            fracture*.22f-craterShade,0.0f,1.0f);
        return {std::max(.22f,clipped),material};
    }
};
struct Sphere
{
    std::vector<glm::vec3> directions;
    std::vector<std::uint32_t> indices;
};
Sphere icosahedron()
{
    const float t=(1.0f+std::sqrt(5.0f))*.5f;
    Sphere s;
    s.directions={{-1,t,0},{1,t,0},{-1,-t,0},{1,-t,0},{0,-1,t},{0,1,t},
        {0,-1,-t},{0,1,-t},{t,0,-1},{t,0,1},{-t,0,-1},{-t,0,1}};
    for(auto& d:s.directions) d=glm::normalize(d);
    s.indices={0,11,5,0,5,1,0,1,7,0,7,10,0,10,11,1,5,9,5,11,4,11,10,2,10,7,6,7,1,8,
        3,9,4,3,4,2,3,2,6,3,6,8,3,8,9,4,9,5,2,4,11,6,2,10,8,6,7,9,8,1};
    return s;
}
bool cancelled(const std::atomic_bool* cancel) { return cancel&&cancel->load(std::memory_order_relaxed); }
bool subdivide(Sphere& sphere,const std::atomic_bool* cancel)
{
    std::unordered_map<std::uint64_t,std::uint32_t> edges;
    edges.reserve(sphere.indices.size()/2);
    std::vector<std::uint32_t> indices;indices.reserve(sphere.indices.size()*4);
    const auto midpoint=[&](std::uint32_t a,std::uint32_t b)
    {
        const auto key=(std::uint64_t(std::min(a,b))<<32)|std::max(a,b);
        const auto found=edges.find(key);if(found!=edges.end())return found->second;
        const auto id=std::uint32_t(sphere.directions.size());
        sphere.directions.push_back(glm::normalize(sphere.directions[a]+sphere.directions[b]));
        edges.emplace(key,id);return id;
    };
    for(std::size_t i=0;i<sphere.indices.size();i+=3)
    {
        if((i%12288)==0&&cancelled(cancel))return false;
        const auto a=sphere.indices[i],b=sphere.indices[i+1],c=sphere.indices[i+2];
        const auto ab=midpoint(a,b),bc=midpoint(b,c),ca=midpoint(c,a);
        indices.insert(indices.end(),{a,ab,ca,b,bc,ab,c,ca,bc,ab,bc,ca});
    }
    sphere.indices=std::move(indices);return true;
}
Mesh evaluate(const Sphere& sphere,const Field& field,const std::atomic_bool* cancel)
{
    Mesh mesh;mesh.indices=sphere.indices;mesh.vertices.reserve(sphere.directions.size());
    // Match the normal footprint to the finest tessellation; avoid amplifying
    // subtriangle octaves into sparkling/spiky shading. All LODs share it.
    const float epsilon=.4f/float(1u<<field.p.subdivisions);
    for(std::size_t i=0;i<sphere.directions.size();++i)
    {
        if((i%256)==0&&cancelled(cancel))return {};
        const auto d=sphere.directions[i];const auto value=field.sample(d);
        const auto tangent=glm::normalize(glm::cross(std::abs(d.y)<.9f?glm::vec3(0,1,0):glm::vec3(1,0,0),d));
        const auto bitangent=glm::cross(d,tangent);
        const auto dp=glm::normalize(d+tangent*epsilon),dm=glm::normalize(d-tangent*epsilon);
        const auto bp=glm::normalize(d+bitangent*epsilon),bm=glm::normalize(d-bitangent*epsilon);
        const auto du=dp*field.sample(dp).radius-dm*field.sample(dm).radius;
        const auto dv=bp*field.sample(bp).radius-bm*field.sample(bm).radius;
        auto normal=glm::normalize(glm::cross(du,dv));
        if(glm::dot(normal,d)<0)normal=-normal;
        Vertex vertex;vertex.position=d*value.radius;vertex.normal=normal;
        // Procedural colors carry the material; UVs are deliberately optional.
        vertex.uv={.5f+std::atan2(d.z,d.x)/6.28318530718f,.5f+std::asin(std::clamp(d.y,-1.0f,1.0f))/3.14159265359f};
        vertex.color=glm::vec4(glm::mix(field.p.rockLow,field.p.rockHigh,value.material),1);
        mesh.vertices.push_back(vertex);
    }
    return mesh;
}
void bounds(Mesh& mesh)
{
    mesh.boundsMin=glm::vec3((std::numeric_limits<float>::max)());mesh.boundsMax=-mesh.boundsMin;
    for(const auto& v:mesh.vertices){mesh.boundsMin=glm::min(mesh.boundsMin,v.position);mesh.boundsMax=glm::max(mesh.boundsMax,v.position);}
}
}
Params sanitize(Params p)
{
    const Params defaults;
    p.diameter=bound(p.diameter,defaults.diameter,.1f,2000);
    p.subdivisions=std::clamp(p.subdivisions,4,7);
    p.elongation=bound(p.elongation,defaults.elongation,.6f,2.0f);
    p.fractureStrength=bound(p.fractureStrength,defaults.fractureStrength,0,1);
    p.erosionStrength=bound(p.erosionStrength,defaults.erosionStrength,0,.3f);
    p.noiseOctaves=std::clamp(p.noiseOctaves,1,8);
    p.craterCount=std::clamp(p.craterCount,0,48);
    p.craterStrength=bound(p.craterStrength,defaults.craterStrength,0,.4f);
    for(int c=0;c<3;++c){p.rockLow[c]=bound(p.rockLow[c],defaults.rockLow[c],0,1);p.rockHigh[c]=bound(p.rockHigh[c],defaults.rockHigh[c],0,1);}
    return p;
}
Meteorite generate(const Params& parameters,const std::atomic_bool* cancel)
{
    Meteorite result;result.params=sanitize(parameters);
    const auto abort=[&]{Meteorite empty;empty.params=result.params;empty.cancelled=true;return empty;};
    if(cancelled(cancel))return abort();
    Field field(result.params);auto sphere=icosahedron();
    for(int level=0;level<=result.params.subdivisions;++level)
    {
        if(level>=result.params.subdivisions-2)
        {
            const auto lod=std::size_t(result.params.subdivisions-level);
            result.lods[lod]=evaluate(sphere,field,cancel);
            if(cancelled(cancel))return abort();
        }
        if(level<result.params.subdivisions&&!subdivide(sphere,cancel))return abort();
    }
    bounds(result.lods[0]);
    const auto extents=result.lods[0].boundsMax-result.lods[0].boundsMin;
    const float scale=result.params.diameter/std::max(extents.x,std::max(extents.y,extents.z));
    const auto centre=(result.lods[0].boundsMax+result.lods[0].boundsMin)*.5f;
    for(auto& mesh:result.lods)
    {
        for(auto& vertex:mesh.vertices)vertex.position=(vertex.position-centre)*scale;
        bounds(mesh);
    }
    result.boundsMin=result.lods[0].boundsMin;result.boundsMax=result.lods[0].boundsMax;
    if(cancelled(cancel))return abort();
    return result;
}
}
