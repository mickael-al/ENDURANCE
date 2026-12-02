#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ProceduralColossus.hpp"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <iterator>
#include <queue>
#include <numeric>
#include <unordered_map>

namespace EnduranceColossus
{
namespace
{
using V = glm::vec3;
constexpr float Pi = 3.14159265358979323846f;
bool finite(float v)
{
    // Works with the engine's fast-math build as well as ordinary IEEE builds.
    std::uint32_t bits; std::memcpy(&bits,&v,sizeof(bits));
    return (bits & 0x7f800000u) != 0x7f800000u;
}
float safe(float value,float fallback,float minimum,float maximum)
{ return std::clamp(finite(value)?value:fallback,minimum,maximum); }
bool cancelled(const std::atomic_bool* c)
{ return c && c->load(std::memory_order_relaxed); }
float smooth(float low,float high,float value)
{
    const float t=std::clamp((value-low)/(high-low),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
V unit(V v)
{
    const float d=glm::dot(v,v);
    return d>1.e-20f?v/std::sqrt(d):V(0,1,0);
}
float smoothMin(float a,float b,float radius)
{
    const float t=std::clamp(0.5f+0.5f*(b-a)/radius,0.0f,1.0f);
    return b+(a-b)*t-radius*t*(1.0f-t);
}
std::uint32_t hash(std::uint32_t x)
{
    x^=x>>16; x*=0x7feb352du; x^=x>>15; x*=0x846ca68bu; return x^(x>>16);
}
struct Random
{
    std::uint32_t state;
    float range(float a,float b)
    { state+=0x9e3779b9u; return a+(b-a)*float(hash(state)>>8)*(1.0f/16777216.0f); }
};
float noise(V p,std::uint32_t seed)
{
    const glm::ivec3 cell(glm::floor(p));
    const V f=p-V(cell),u=f*f*(V(3)-2.0f*f);
    float values[8];
    for(unsigned i=0;i<8;++i)
    {
        const auto x=std::uint32_t(cell.x+int(i&1));
        const auto y=std::uint32_t(cell.y+int((i>>1)&1));
        const auto z=std::uint32_t(cell.z+int((i>>2)&1));
        values[i]=float(hash(x*0x8da6b343u^y*0xd8163841u^z*0xcb1ab31fu^seed)>>8)*(2.0f/16777216.0f)-1;
    }
    return glm::mix(glm::mix(glm::mix(values[0],values[1],u.x),glm::mix(values[2],values[3],u.x),u.y),
                    glm::mix(glm::mix(values[4],values[5],u.x),glm::mix(values[6],values[7],u.x),u.y),u.z);
}
float roundedBox(V point,V center,V halfExtent,float roundness)
{
    const V q=glm::abs(point-center)-halfExtent;
    return glm::length(glm::max(q,V(0)))+std::min(std::max(q.x,std::max(q.y,q.z)),0.0f)-roundness;
}
float ellipsoid(V point,V center,V radius)
{
    const V q=(point-center)/radius;
    return (glm::length(q)-1.0f)*std::min(radius.x,std::min(radius.y,radius.z));
}
float taperedCapsule(V point,V a,V b,float radiusA,float radiusB)
{
    const V segment=b-a;
    const float t=std::clamp(glm::dot(point-a,segment)/glm::dot(segment,segment),0.0f,1.0f);
    return glm::length(point-a-t*segment)-glm::mix(radiusA,radiusB,t);
}
struct LegShape
{
    V hip,knee,ankle;
    float radius;
};
struct Peak
{
    V center;
    float radiusX,radiusZ,height,cosine,sine;
    float distance(V point) const
    {
        const V q=point-center;
        const float x=q.x*cosine+q.z*sine,z=q.z*cosine-q.x*sine;
        // A pyramid creates actual planar flanks and a ridge silhouette. Several
        // overlapping peaks form the massif before any small erosion is added.
        const float side=std::abs(x)/radiusX+std::abs(z)/radiusZ+q.y/height-1;
        const float scale=1/std::sqrt(1/(radiusX*radiusX)+1/(radiusZ*radiusZ)+1/(height*height));
        return std::max(side*scale,-q.y);
    }
};
struct Field
{
    Params params;
    std::array<LegShape,4> legs;
    std::array<Peak,7> peaks;
    V minimum,maximum;
    float width,bodyLength,headZ;

    explicit Field(Params p):params(p),width(p.bodyWidth),bodyLength(p.bodyLength)
    {
        headZ=bodyLength*.5f+.02f;
        for(int i=0;i<4;++i)
        {
            const float side=(i&1)?1.0f:-1.0f,front=i<2?1.0f:-1.0f;
            auto& leg=legs[std::size_t(i)];
            leg.hip={side*width*.35f,.60f,front*bodyLength*.32f};
            leg.knee=leg.hip+V(side*.024f,-.27f,front*.045f);
            leg.ankle=leg.hip+V(side*.060f,-.51f,front*.015f);
            leg.radius=p.legThickness;
        }
        Random random{p.seed^0x4d4f554eu};
        for(std::size_t i=0;i<peaks.size();++i)
        {
            const float offset=float(i)/float(peaks.size()-1)-.5f;
            auto& peak=peaks[i];
            peak.center={random.range(-.10f,.10f)*width,.63f,offset*bodyLength*.76f};
            peak.radiusX=width*random.range(.54f,.76f);
            peak.radiusZ=bodyLength*random.range(.48f,.68f);
            const float central=1.0f-.62f*std::pow(std::abs(offset)*2,.70f);
            peak.height=.13f+p.mountainHeight*central*random.range(.92f,1.12f);
            const float angle=random.range(-.25f,.25f);
            peak.cosine=std::cos(angle); peak.sine=std::sin(angle);
        }
        // Guaranteed exterior shell around all allowed proportions. The model
        // is sampled in its own space; changing exported height never changes
        // the fracture layout or sampling cost.
        minimum={-width*.7f-p.legThickness-.10f,-.055f,-bodyLength*.75f-.18f};
        maximum={-minimum.x,.95f+p.mountainHeight*1.2f,headZ+p.headLength+.22f};
        for(const auto& peak:peaks)
        {
            const float rx=std::abs(peak.cosine)*peak.radiusX+std::abs(peak.sine)*peak.radiusZ;
            const float rz=std::abs(peak.sine)*peak.radiusX+std::abs(peak.cosine)*peak.radiusZ;
            minimum=glm::min(minimum,peak.center-V(rx+.08f,.08f,rz+.08f));
            maximum=glm::max(maximum,peak.center+V(rx+.08f,peak.height+.08f,rz+.08f));
        }
    }

    float bodyDistance(V p) const
    {
        const float torso=roundedBox(p,{0,.625f,-.025f},{width*.36f,.075f,bodyLength*.37f},.12f);
        const float belly=ellipsoid(p,{0,.56f,-.025f},{width*.49f,.20f,bodyLength*.53f});
        return smoothMin(torso,belly,.045f);
    }
    float headDistance(V p) const
    {
        // A broad cliff-like slab with a sloping cut underneath. Its bevel is
        // small enough to read as stone, and the forward edge slopes into a
        // blunt beak instead of ending in a rounded animal muzzle.
        float head=roundedBox(p,{0,.625f,headZ+params.headLength*.08f},
            {width*.34f,.17f,params.headLength*.66f},.023f);
        const float underside=.49f-.23f*(p.z-headZ);
        const float front=p.z-(headZ+params.headLength*.78f)+.40f*(p.y-.53f);
        const float top=p.y-(.79f-.15f*(p.z-headZ));
        head=std::max(head,front);
        head=std::max(head,top);
        return std::max(head,underside-p.y);
    }

    float legDistance(V p,std::size_t index) const
    {
        const auto& l=legs[index];
        float d=taperedCapsule(p,l.hip,l.knee,l.radius*1.20f,l.radius*.91f);
        d=smoothMin(d,taperedCapsule(p,l.knee,l.ankle,l.radius*.91f,l.radius*.97f),.035f);
        // The pillar flares into the ground, without a separate boot-like foot.
        const float foot=taperedCapsule(p,l.ankle+V(0,.045f,0),
            l.ankle+V(0,-.095f,.01f),l.radius*.99f,l.radius*1.18f);
        return smoothMin(d,foot,.045f);
    }
    float base(V p) const
    {
        float d=bodyDistance(p);
        d=smoothMin(d,headDistance(p),.025f);
        for(std::size_t i=0;i<legs.size();++i) d=smoothMin(d,legDistance(p,i),.045f);
        // Broad supporting ridge joins the foothills into one massif instead
        // of placing separate pyramid-shaped teeth on a flat tabletop.
        const Peak foothills{{0,.59f,-bodyLength*.035f},width*.70f,bodyLength*.70f,
            .28f+params.mountainHeight*.36f,1,0};
        float massif=foothills.distance(p);
        for(const auto& peak:peaks) massif=smoothMin(massif,peak.distance(p),.025f);
        // Keep the mountain's lower footprint inside the load-bearing body.
        // Otherwise broad clipped pyramids produce wafer-thin roof eaves.
        const float support=roundedBox(p,{0,.70f,-.025f},
            {width*.45f,2.0f,bodyLength*.44f},.035f);
        massif=std::max(massif,support);
        d=smoothMin(d,massif,.045f);
        return d;
    }
    float strata(V p) const
    {
        return (p.y+.065f*p.z+.035f*std::sin(p.x*4.2f))*13.0f/params.strataScale;
    }
    float operator()(V p) const
    {
        float d=base(p);
        if(std::abs(d)<.075f)
        {
            const float layer=strata(p),fraction=layer-std::floor(layer);
            // Layer lips are terraces, rather than a sine-wave ripple. Surface
            // cracks use two oblique plane families and remain shallow enough
            // to preserve the solid anatomical structure.
            const float terrace=(smooth(.10f,.23f,fraction)-smooth(.79f,.93f,fraction)-.45f);
            const float warp=noise(p*3.1f,params.seed^0x524f434bu);
            const float planeA=(p.x*.84f+p.z*.54f)*9.1f+warp*.13f;
            const float planeB=(-p.x*.48f+p.z*.88f+p.y*.23f)*7.3f+warp*.17f;
            const auto seam=[](float v) { const float f=v-std::floor(v); return 1-smooth(.015f,.10f,std::min(f,1-f)); };
            const float fractures=std::max(seam(planeA),seam(planeB));
            const float ground=smooth(.018f,.10f,p.y);
            const float terraceRegion=smooth(.42f,.74f,p.y);
            const float brokenLayer=.45f+.55f*smooth(-.3f,.6f,noise(V(p.x*8,p.y*1.5f,p.z*8),params.seed^0x4c415952u));
            const float erosion=noise(p*15.0f,params.seed^0x45524f53u);
            d+=ground*(terrace*.012f*terraceRegion*brokenLayer*params.fractureStrength+
                fractures*.008f*params.fractureStrength+
                erosion*.012f*params.erosionStrength+warp*.015f*params.erosionStrength);
        }
        // The sole is a common plane at every LOD; rock never protrudes below it.
        return std::max(d,-p.y);
    }
    V normal(V p,float step) const
    {
        const float h=step*.18f;
        return unit(V((*this)(p+V(h,0,0))-(*this)(p-V(h,0,0)),
            (*this)(p+V(0,h,0))-(*this)(p-V(0,h,0)),
            (*this)(p+V(0,0,h))-(*this)(p-V(0,0,h))));
    }
    glm::vec4 color(V p) const
    {
        const float layer=strata(p);
        const float mix=std::clamp(.48f+.18f*noise(p*5.7f,params.seed^0x434f4c52u)+
            .045f*std::sin(layer*2*Pi),0.f,1.f);
        return glm::vec4(glm::mix(params.rockLow,params.rockHigh,mix),1);
    }
    void skin(Vertex& vertex) const
    {
        const V p=vertex.position;
        std::size_t closest=0;
        float closestDistance=std::numeric_limits<float>::max();
        for(std::size_t i=0;i<legs.size();++i)
        {
            const float distance=legDistance(p,i);
            if(distance<closestDistance) { closestDistance=distance; closest=i; }
        }
        // Preserve the heavy torso and mountain as one rigid region. The skin
        // blends only in explicit shoulder/knee/ankle bands, independent of LOD.
        const float legAmount=(1-smooth(.50f,.645f,p.y))*
            (1-smooth(.012f,.070f,closestDistance))*
            (1-smooth(.015f,.095f,closestDistance-bodyDistance(p)));
        if(legAmount>.001f)
        {
            const auto first=std::uint16_t(4+closest*3);
            const float ankle=1-smooth(.105f,.18f,p.y);
            const float upper=smooth(.29f,.39f,p.y);
            vertex.joints={{1,first,std::uint16_t(first+1),std::uint16_t(first+2)}};
            vertex.weights={1-legAmount,legAmount*(1-ankle)*upper,
                legAmount*(1-ankle)*(1-upper),legAmount*ankle};
        }
        else
        {
            const float head=smooth(bodyLength*.36f,headZ+.025f,p.z)*(1-smooth(.73f,.83f,p.y));
            const float neck=(1-head)*smooth(bodyLength*.23f,bodyLength*.40f,p.z)*.35f;
            vertex.joints={{1,2,3,0}};
            vertex.weights={1-head-neck,neck,head,0};
        }
        vertex.weights/=vertex.weights.x+vertex.weights.y+vertex.weights.z+vertex.weights.w;
    }
};

void triangle(Mesh& mesh,std::uint32_t a,std::uint32_t b,std::uint32_t c,V outward)
{
    if(a==b || b==c || a==c) return;
    const V normal=glm::cross(mesh.vertices[b].position-mesh.vertices[a].position,
                              mesh.vertices[c].position-mesh.vertices[a].position);
    if(glm::dot(normal,normal)<=1.e-24f) return;
    if(glm::dot(normal,outward)<0) std::swap(b,c);
    mesh.indices.insert(mesh.indices.end(),{a,b,c});
}
Mesh extract(const Field& field,int resolution,const std::atomic_bool* cancel)
{
    Mesh mesh;
    const float step=1.0f/float(resolution);
    const V extent=field.maximum-field.minimum;
    const glm::ivec3 cells(glm::ceil(extent/step));
    const glm::ivec3 samples=cells+glm::ivec3(1);
    const auto id=[&](int x,int y,int z) { return std::uint32_t((z*samples.y+y)*samples.x+x); };
    const auto position=[&](int x,int y,int z) { return field.minimum+V(x,y,z)*step; };
    std::vector<float> values(std::size_t(samples.x)*samples.y*samples.z);
    for(int z=0;z<samples.z;++z)
    {
        if(cancelled(cancel)) return {};
        for(int y=0;y<samples.y;++y) for(int x=0;x<samples.x;++x)
        {
            float value=field(position(x,y,z));
            // Avoid coincident edge intersections at exact grid corners.
            const float epsilon=step*.0002f;
            if(std::abs(value)<epsilon) value=value<0?-epsilon:epsilon;
            values[id(x,y,z)]=value;
        }
    }
    std::unordered_map<std::uint64_t,std::uint32_t> edges;
    edges.reserve(std::size_t(resolution)*resolution*16);
    mesh.vertices.reserve(std::size_t(resolution)*resolution*8);
    mesh.indices.reserve(std::size_t(resolution)*resolution*48);
    constexpr int offset[8][3]={{0,0,0},{1,0,0},{1,1,0},{0,1,0},{0,0,1},{1,0,1},{1,1,1},{0,1,1}};
    constexpr int tetrahedra[6][4]={{0,5,1,6},{0,1,2,6},{0,2,3,6},{0,3,7,6},{0,7,4,6},{0,4,5,6}};
    for(int z=0;z<cells.z;++z)
    {
        if(cancelled(cancel)) return {};
        for(int y=0;y<cells.y;++y) for(int x=0;x<cells.x;++x)
        {
            std::uint32_t ids[8]; float valuesAtCorner[8]; V positions[8]; unsigned mask=0;
            for(int corner=0;corner<8;++corner)
            {
                const int cx=x+offset[corner][0],cy=y+offset[corner][1],cz=z+offset[corner][2];
                ids[corner]=id(cx,cy,cz); valuesAtCorner[corner]=values[ids[corner]];
                positions[corner]=position(cx,cy,cz);
                if(valuesAtCorner[corner]<0) mask|=1u<<corner;
            }
            if(mask==0 || mask==255) continue;
            const auto edge=[&](int a,int b)
            {
                if(ids[a]>ids[b]) std::swap(a,b);
                const std::uint64_t key=(std::uint64_t(ids[a])<<32)|ids[b];
                const auto found=edges.find(key); if(found!=edges.end()) return found->second;
                const float t=valuesAtCorner[a]/(valuesAtCorner[a]-valuesAtCorner[b]);
                Vertex v;
                v.position=glm::mix(positions[a],positions[b],t);
                v.normal=field.normal(v.position,step);
                v.color=field.color(v.position);
                // Stable planar coordinates are supplied for interchange; the
                // laboratory and portable export use the generated vertex colors.
                v.uv={v.position.x,v.position.z};
                field.skin(v);
                const auto index=std::uint32_t(mesh.vertices.size());
                mesh.vertices.push_back(v); edges.emplace(key,index); return index;
            };
            for(const auto& tetra:tetrahedra)
            {
                int inside[4],outside[4],ni=0,no=0;
                for(int c:tetra) { if(valuesAtCorner[c]<0) inside[ni++]=c; else outside[no++]=c; }
                if(ni==0 || ni==4) continue;
                V inCenter(0),outCenter(0);
                for(int i=0;i<ni;++i) inCenter+=positions[inside[i]];
                for(int i=0;i<no;++i) outCenter+=positions[outside[i]];
                const V outward=outCenter/float(no)-inCenter/float(ni);
                if(ni==1) triangle(mesh,edge(inside[0],outside[0]),edge(inside[0],outside[1]),edge(inside[0],outside[2]),outward);
                else if(ni==3) triangle(mesh,edge(outside[0],inside[0]),edge(outside[0],inside[1]),edge(outside[0],inside[2]),outward);
                else
                {
                    const auto a=edge(inside[0],outside[0]),b=edge(inside[0],outside[1]);
                    const auto c=edge(inside[1],outside[0]),d=edge(inside[1],outside[1]);
                    triangle(mesh,a,b,c,outward); triangle(mesh,b,d,c,outward);
                }
            }
        }
    }
    return mesh;
}


void removeDetachedSamples(Mesh& mesh,const std::atomic_bool* cancel)
{
    // Erosion of a sub-cell peak can isolate a few closed triangles at extreme
    // settings. Keep the anatomical body; detached rocks are a separate future
    // authoring feature and must not silently become free-floating skinned bits.
    std::vector<std::uint32_t> parents(mesh.vertices.size());
    std::iota(parents.begin(),parents.end(),0u);
    const auto root=[&](std::uint32_t index)
    {
        while(parents[index]!=index)
        {
            parents[index]=parents[parents[index]];
            index=parents[index];
        }
        return index;
    };
    for(std::size_t i=0;i<mesh.indices.size();i+=3)
    {
        if((i&4095u)==0 && cancelled(cancel)) return;
        const auto a=root(mesh.indices[i]),b=root(mesh.indices[i+1]),c=root(mesh.indices[i+2]);
        parents[a]=b; parents[root(b)]=root(c);
    }
    std::vector<std::uint32_t> counts(parents.size(),0);
    for(std::size_t i=0;i<mesh.indices.size();i+=3) ++counts[root(mesh.indices[i])];
    if(counts.empty()) return;
    const auto largest=std::uint32_t(std::max_element(counts.begin(),counts.end())-counts.begin());
    if(std::size_t(counts[largest])*3==mesh.indices.size()) return;
    std::vector<std::uint32_t> remap(parents.size(),std::numeric_limits<std::uint32_t>::max());
    std::vector<Vertex> vertices;
    std::size_t output=0;
    for(std::size_t i=0;i<mesh.indices.size();i+=3)
    {
        if(root(mesh.indices[i])!=largest) continue;
        for(int corner=0;corner<3;++corner)
        {
            const auto original=mesh.indices[i+std::size_t(corner)];
            if(remap[original]==std::numeric_limits<std::uint32_t>::max())
            {
                remap[original]=std::uint32_t(vertices.size());
                vertices.push_back(mesh.vertices[original]);
            }
            mesh.indices[output++]=remap[original];
        }
    }
    mesh.indices.resize(output); mesh.vertices.swap(vertices);
}

struct Quadric
{
    // Symmetric homogeneous 4x4 matrix, stored in its upper triangle.
    double q[10]{};
    void plane(V normal,double d)
    {
        const double x=normal.x,y=normal.y,z=normal.z;
        const double v[10]{x*x,x*y,x*z,x*d,y*y,y*z,y*d,z*z,z*d,d*d};
        for(int i=0;i<10;++i) q[i]+=v[i];
    }
    Quadric operator+(const Quadric& other) const
    { Quadric r; for(int i=0;i<10;++i) r.q[i]=q[i]+other.q[i]; return r; }
    double cost(V p) const
    {
        const double x=p.x,y=p.y,z=p.z;
        return (std::max)(0.0,q[0]*x*x+2*q[1]*x*y+2*q[2]*x*z+2*q[3]*x+
            q[4]*y*y+2*q[5]*y*z+2*q[6]*y+q[7]*z*z+2*q[8]*z+q[9]);
    }
    V best(V a,V b) const
    {
        V result=(a+b)*.5f;
        double score=cost(result);
        for(V p:{a,b}) { const double c=cost(p); if(c<score) { score=c; result=p; } }
        const double A=q[0],B=q[1],C=q[2],D=q[4],E=q[5],F=q[7];
        const double det=A*(D*F-E*E)-B*(B*F-C*E)+C*(B*E-C*D);
        if(std::abs(det)>1.e-12)
        {
            const double x=-q[3],y=-q[6],z=-q[8];
            const V p{float(((D*F-E*E)*x+(C*E-B*F)*y+(B*E-C*D)*z)/det),
                float(((C*E-B*F)*x+(A*F-C*C)*y+(B*C-A*E)*z)/det),
                float(((B*E-C*D)*x+(B*C-A*E)*y+(A*D-B*B)*z)/det)};
            if(dot(p-(a+b)*.5f,p-(a+b)*.5f)<dot(a-b,a-b)*4.f && cost(p)<score) result=p;
        }
        return result;
    }
};
void simplify(Mesh& mesh,const Field& field,float sampleStep,const std::atomic_bool* cancel)
{
    // Field extraction oversamples smooth faces because every cube contains six
    // tetrahedra. Collapse only manifold edges whose local triangles keep their
    // orientation. QEM retains the silhouette and sharp cavity boundaries.
    struct Face { std::array<std::uint32_t,3> v; bool live=true; };
    struct Candidate
    {
        double cost; std::uint32_t a,b,versionA,versionB; V position;
        bool operator<(const Candidate& r) const
        { if(cost!=r.cost) return cost>r.cost; if(a!=r.a) return a>r.a; return b>r.b; }
    };
    const auto vertexCount=mesh.vertices.size(),faceCount=mesh.indices.size()/3;
    if(faceCount<100) return;
    std::vector<Face> faces; faces.reserve(faceCount);
    std::vector<Quadric> quadrics(vertexCount);
    std::vector<std::vector<std::uint32_t>> adjacent(vertexCount);
    std::vector<std::uint32_t> versions(vertexCount,0);
    std::vector<bool> alive(vertexCount,true);
    for(std::size_t i=0;i<faceCount;++i)
    {
        if((i&4095u)==0 && cancelled(cancel)) return;
        const std::array<std::uint32_t,3> tri{mesh.indices[i*3],mesh.indices[i*3+1],mesh.indices[i*3+2]};
        faces.push_back({tri,true});
        const V a=mesh.vertices[tri[0]].position,b=mesh.vertices[tri[1]].position,c=mesh.vertices[tri[2]].position;
        const V normal=unit(cross(b-a,c-a)); const double d=-dot(normal,a);
        for(auto id:tri) { quadrics[id].plane(normal,d); adjacent[id].push_back(std::uint32_t(i)); }
    }
    std::priority_queue<Candidate> queue;
    const auto enqueue=[&](std::uint32_t a,std::uint32_t b)
    {
        if(a==b || !alive[a] || !alive[b]) return;
        if(a>b) std::swap(a,b);
        const Quadric q=quadrics[a]+quadrics[b];
        const V p=q.best(mesh.vertices[a].position,mesh.vertices[b].position);
        queue.push({q.cost(p),a,b,versions[a],versions[b],p});
    };
    std::vector<std::uint64_t> edges; edges.reserve(faceCount*3);
    for(const auto& f:faces) for(int k=0;k<3;++k)
    {
        auto a=f.v[k],b=f.v[(k+1)%3]; if(a>b) std::swap(a,b);
        edges.push_back((std::uint64_t(a)<<32)|b);
    }
    std::sort(edges.begin(),edges.end()); edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
    for(std::size_t i=0;i<edges.size();++i)
    {
        if((i&4095u)==0 && cancelled(cancel)) return;
        const auto edge=edges[i]; enqueue(std::uint32_t(edge>>32),std::uint32_t(edge));
    }
    edges.clear(); edges.shrink_to_fit();
    const std::size_t target=std::size_t(faceCount*.28);
    std::size_t remaining=faceCount,iterations=0;
    std::vector<std::uint32_t> local,neighborsA,neighborsB,intersection;
    std::vector<std::array<std::uint32_t,3>> newFaces;
    while(remaining>target && !queue.empty())
    {
        if((++iterations&4095u)==0 && cancelled(cancel)) return;
        const Candidate candidate=queue.top(); queue.pop();
        const auto a=candidate.a,b=candidate.b;
        if(!alive[a] || !alive[b] || versions[a]!=candidate.versionA || versions[b]!=candidate.versionB) continue;
        // Stop before high-frequency rock details are lost. This threshold is
        // in fixed anatomical coordinates, independent of exported scale.
        if(candidate.cost>0.000006) break;
        local=adjacent[a]; local.insert(local.end(),adjacent[b].begin(),adjacent[b].end());
        std::sort(local.begin(),local.end()); local.erase(std::unique(local.begin(),local.end()),local.end());
        neighborsA.clear(); neighborsB.clear(); newFaces.clear(); int shared=0; bool valid=true;
        for(auto fi:local)
        {
            const auto& f=faces[fi]; if(!f.live) continue;
            const bool hasA=f.v[0]==a||f.v[1]==a||f.v[2]==a;
            const bool hasB=f.v[0]==b||f.v[1]==b||f.v[2]==b;
            if(!hasA && !hasB) continue;
            for(auto v:f.v) if(v!=a && v!=b) { if(hasA) neighborsA.push_back(v); if(hasB) neighborsB.push_back(v); }
            if(hasA && hasB) { ++shared; continue; }
            auto canonical=f.v;
            for(auto& vertex:canonical) if(vertex==b) vertex=a;
            std::sort(canonical.begin(),canonical.end()); newFaces.push_back(canonical);
            V old[3],next[3];
            for(int k=0;k<3;++k) { old[k]=mesh.vertices[f.v[k]].position; next[k]=(f.v[k]==a||f.v[k]==b)?candidate.position:old[k]; }
            const V before=cross(old[1]-old[0],old[2]-old[0]),after=cross(next[1]-next[0],next[2]-next[0]);
            const float beforeSq=dot(before,before),afterSq=dot(after,after);
            if(afterSq<1.e-20f || dot(before,after)<.35f*std::sqrt(beforeSq*afterSq)) { valid=false; break; }
        }
        if(!valid || shared!=2) continue;
        std::sort(newFaces.begin(),newFaces.end());
        if(std::adjacent_find(newFaces.begin(),newFaces.end())!=newFaces.end()) continue;
        const auto unique=[](std::vector<std::uint32_t>& v) { std::sort(v.begin(),v.end()); v.erase(std::unique(v.begin(),v.end()),v.end()); };
        unique(neighborsA); unique(neighborsB); intersection.clear();
        std::set_intersection(neighborsA.begin(),neighborsA.end(),neighborsB.begin(),neighborsB.end(),std::back_inserter(intersection));
        if(intersection.size()!=2) continue; // Link condition: preserve topology.
        mesh.vertices[a].position=candidate.position;
        quadrics[a]=quadrics[a]+quadrics[b]; alive[b]=false; ++versions[a]; ++versions[b];
        adjacent[a].clear(); adjacent[b].clear();
        for(auto fi:local)
        {
            auto& f=faces[fi]; if(!f.live) continue;
            for(auto& v:f.v) if(v==b) v=a;
            if(f.v[0]==f.v[1] || f.v[1]==f.v[2] || f.v[0]==f.v[2]) { f.live=false; --remaining; continue; }
            if(f.v[0]==a||f.v[1]==a||f.v[2]==a) adjacent[a].push_back(fi);
        }
        for(auto fi:adjacent[a]) for(auto v:faces[fi].v) if(v!=a) enqueue(a,v);
    }
    std::vector<std::uint32_t> remap(vertexCount,(std::numeric_limits<std::uint32_t>::max)());
    std::vector<Vertex> vertices; vertices.reserve(remaining/2+2);
    mesh.indices.clear(); mesh.indices.reserve(remaining*3);
    std::size_t visited=0;
    for(const auto& f:faces) if(f.live) for(auto id:f.v)
    {
        if((++visited&1023u)==0 && cancelled(cancel)) return;
        if(remap[id]==(std::numeric_limits<std::uint32_t>::max)())
        {
            auto v=mesh.vertices[id];
            v.normal=field.normal(v.position,sampleStep);
            v.color=field.color(v.position);
            v.uv={v.position.x,v.position.z};
            field.skin(v);
            remap[id]=std::uint32_t(vertices.size()); vertices.push_back(v);
        }
        mesh.indices.push_back(remap[id]);
    }
    mesh.vertices.swap(vertices);
}

void makeRig(Colossus& result,const Field& field,float scale,float floor)
{
    std::vector<V> positions;
    const auto add=[&](const char* name,int parent,V position)
    {
        const V global=(position-V(0,floor,0))*scale;
        const V local=parent>=0?global-positions[std::size_t(parent)]:global;
        result.bones.push_back({name,parent,glm::translate(glm::mat4(1),local),
            glm::translate(glm::mat4(1),-global)});
        positions.push_back(global);
    };
    add("Root",-1,{0,floor,0});
    add("Torso",0,{0,.59f,0});
    add("Neck",1,{0,.62f,field.bodyLength*.38f});
    add("Head",2,{0,.60f,field.headZ});
    const char* names[4][3]={{"FrontLeft_Upper","FrontLeft_Lower","FrontLeft_Foot"},
        {"FrontRight_Upper","FrontRight_Lower","FrontRight_Foot"},
        {"RearLeft_Upper","RearLeft_Lower","RearLeft_Foot"},
        {"RearRight_Upper","RearRight_Lower","RearRight_Foot"}};
    for(std::size_t i=0;i<field.legs.size();++i)
    {
        const auto& leg=field.legs[i];
        const int base=int(result.bones.size());
        add(names[i][0],1,leg.hip); add(names[i][1],base,leg.knee); add(names[i][2],base+1,leg.ankle);
        auto& chain=result.legs[i];
        chain.joints={{std::uint16_t(base),std::uint16_t(base+1),std::uint16_t(base+2)}};
        const float direction=i<2?1.0f:-1.0f;
        chain.pole=(leg.knee+V(0,0,.4f*direction)-V(0,floor,0))*scale;
        chain.footOffset=V(0,floor-leg.ankle.y,0)*scale;
    }
}
}

Params sanitize(Params p)
{
    const Params defaults;
    p.height=safe(p.height,defaults.height,.05f,10000.0f);
    p.resolution=std::clamp(p.resolution,32,112);
    p.bodyLength=safe(p.bodyLength,defaults.bodyLength,.70f,1.60f);
    p.bodyWidth=safe(p.bodyWidth,defaults.bodyWidth,.55f,1.0f);
    // Maintain separate stance pillars even for short/narrow bodies.
    const float maxLeg=std::min(.21f,std::min(p.bodyWidth*.26f,p.bodyLength*.25f));
    p.legThickness=safe(p.legThickness,defaults.legThickness,.10f,maxLeg);
    p.mountainHeight=safe(p.mountainHeight,defaults.mountainHeight,.18f,.80f);
    p.headLength=safe(p.headLength,defaults.headLength,.20f,.48f);
    p.strataScale=safe(p.strataScale,defaults.strataScale,.6f,2.0f);
    p.fractureStrength=safe(p.fractureStrength,defaults.fractureStrength,0,1.5f);
    p.erosionStrength=safe(p.erosionStrength,defaults.erosionStrength,0,1.5f);
    for(int i=0;i<3;++i)
    {
        p.rockLow[i]=safe(p.rockLow[i],defaults.rockLow[i],0,1);
        p.rockHigh[i]=safe(p.rockHigh[i],defaults.rockHigh[i],0,1);
    }
    return p;
}

Colossus generate(const Params& parameters,const std::atomic_bool* cancel)
{
    const auto started=std::chrono::steady_clock::now();
    Colossus result; result.params=sanitize(parameters);
    const auto abort=[&]() { Colossus empty; empty.params=result.params; empty.cancelled=true; return empty; };
    if(cancelled(cancel)) return abort();
    const Field field(result.params);
    result.statistics.resolutions={{result.params.resolution,
        std::max(20,int(std::lround(result.params.resolution*.625f))),
        std::max(14,int(std::lround(result.params.resolution*.375f)))}};
    for(std::size_t i=0;i<LodCount;++i)
    {
        result.lods[i]=extract(field,result.statistics.resolutions[i],cancel);
        if(cancelled(cancel)) return abort();
        removeDetachedSamples(result.lods[i],cancel);
        if(cancelled(cancel)) return abort();
        simplify(result.lods[i],field,1.0f/result.statistics.resolutions[i],cancel);
        if(cancelled(cancel)) return abort();
        result.statistics.triangles[i]=std::uint32_t(result.lods[i].indices.size()/3);
    }
    if(result.lods[0].vertices.empty()) return result;
    V low(std::numeric_limits<float>::max()),high(-std::numeric_limits<float>::max());
    for(const auto& lod:result.lods) for(const auto& v:lod.vertices)
    { low=glm::min(low,v.position); high=glm::max(high,v.position); }
    // Bounds cover all sampling levels so no LOD exceeds the requested height.
    // One transformation for geometry and the rig, never normalize individual
    // LODs independently (which would move feet and alter bind matrices).
    const float scale=result.params.height/std::max(high.y-low.y,1.e-5f);
    const float floor=low.y;
    result.boundsMin=V(std::numeric_limits<float>::max());
    result.boundsMax=V(-std::numeric_limits<float>::max());
    for(auto& lod:result.lods)
    {
        for(auto& v:lod.vertices)
        {
            v.position=(v.position-V(0,floor,0))*scale;
            result.boundsMin=glm::min(result.boundsMin,v.position);
            result.boundsMax=glm::max(result.boundsMax,v.position);
        }
    }
    makeRig(result,field,scale,floor);
    if(cancelled(cancel)) return abort();
    result.statistics.generationMilliseconds=std::chrono::duration<double,std::milli>(
        std::chrono::steady_clock::now()-started).count();
    return result;
}
}
