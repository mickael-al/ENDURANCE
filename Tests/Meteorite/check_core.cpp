#include "ProceduralMeteorite.hpp"
#include "ProceduralMeteoriteExport.hpp"
#include "hv/cpputil/json.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
using namespace EnduranceMeteorite;
void check(bool good,const char* why){if(!good)throw std::runtime_error(why);}
std::uint32_t word(const std::string& s,std::size_t p)
{ return std::uint32_t(std::uint8_t(s[p]))|(std::uint32_t(std::uint8_t(s[p+1]))<<8)|
    (std::uint32_t(std::uint8_t(s[p+2]))<<16)|(std::uint32_t(std::uint8_t(s[p+3]))<<24); }
std::string read(const std::string& path)
{std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void geometry(const Meteorite& asset)
{
    check(!asset.cancelled,"unexpected cancellation");
    const auto extents=asset.boundsMax-asset.boundsMin;
    check(std::abs(std::max(extents.x,std::max(extents.y,extents.z))-asset.params.diameter)<.002f,"metre extent wrong");
    for(unsigned lod=0;lod<3;++lod)
    {
        const auto& mesh=asset.lods[lod];
        check(mesh.indices.size()==std::size_t(60)*(1u<<(2*(asset.params.subdivisions-int(lod)))),"LOD triangle count wrong");
        std::map<std::pair<unsigned,unsigned>,std::pair<unsigned,int>> edges;
        std::vector<std::vector<unsigned>> adjacency(mesh.vertices.size());
        double volume=0;
        for(std::size_t t=0;t<mesh.indices.size();t+=3)
        {
            const unsigned ids[]{mesh.indices[t],mesh.indices[t+1],mesh.indices[t+2]};
            for(unsigned i:ids)check(i<mesh.vertices.size(),"bad vertex index");
            const auto a=mesh.vertices[ids[0]].position,b=mesh.vertices[ids[1]].position,c=mesh.vertices[ids[2]].position;
            check(glm::length(glm::cross(b-a,c-a))>1.e-10f,"degenerate triangle");
            volume+=glm::dot(glm::dvec3(a),glm::cross(glm::dvec3(b),glm::dvec3(c)))/6;
            for(unsigned e=0;e<3;++e)
            {
                const auto a=ids[e],b=ids[(e+1)%3];auto& edge=edges[{std::min(a,b),std::max(a,b)}];
                ++edge.first;edge.second+=a<b?1:-1;adjacency[a].push_back(b);adjacency[b].push_back(a);
            }
        }
        check(volume>0,"inverted shell");
        for(const auto& edge:edges)check(edge.second.first==2&&edge.second.second==0,"non-manifold or inconsistent shell");
        check(long(mesh.vertices.size())-long(edges.size())+long(mesh.indices.size()/3)==2,"wrong closed topology");
        std::vector<bool> reached(mesh.vertices.size());std::vector<unsigned> pending{0};reached[0]=true;
        for(std::size_t i=0;i<pending.size();++i)for(auto n:adjacency[pending[i]])if(!reached[n]){reached[n]=true;pending.push_back(n);}
        check(pending.size()==mesh.vertices.size(),"disconnected fragments");
        for(const auto& v:mesh.vertices)
        {
            check(std::abs(glm::length(v.normal)-1)<.001f,"invalid normal");
            check(v.color.a==1&&v.color.r>=0&&v.color.r<=1,"invalid material");
            check(std::isfinite(glm::length(v.position)),"nonfinite geometry");
        }
        if(lod>0)
            for(std::size_t i=0;i<mesh.vertices.size();++i)
                check(mesh.vertices[i].position==asset.lods[0].vertices[i].position&&
                    mesh.vertices[i].normal==asset.lods[0].vertices[i].normal,"LOD field/scale mismatch");
    }
}
int main(int argc,char** argv)
{
    try
    {
        check(argc==2,"expected export directory");Params p;p.subdivisions=4;
        auto first=generate(p);geometry(first);auto again=generate(p);
        check(first.lods[0].indices==again.lods[0].indices,"nondeterministic topology");
        for(std::size_t i=0;i<first.lods[0].vertices.size();++i)
            check(first.lods[0].vertices[i].position==again.lods[0].vertices[i].position,"nondeterministic field");
        for(unsigned seed:{0u,42u,38791u}){p.seed=seed;geometry(generate(p));}
        p.erosionStrength=.3f;p.fractureStrength=1;p.craterCount=48;p.craterStrength=.4f;p.elongation=.6f;
        geometry(generate(p));
        p.diameter=std::numeric_limits<float>::quiet_NaN();p.elongation=std::numeric_limits<float>::infinity();
        auto safe=sanitize(p);check(safe.diameter==20&&safe.elongation==1.35f,"nonfinite parameters accepted");
        std::atomic_bool cancel{true};const auto aborted=generate(p,&cancel);
        check(aborted.cancelled&&aborted.lods[0].vertices.empty(),"partial cancellation returned mesh");
        // Editor cancellation can arrive after work has already started;
        // never publish a mixture of completed and absent LODs.
        std::atomic_bool during{false};Meteorite interrupted;
        Params slow;slow.subdivisions=7;slow.craterCount=48;
        std::thread worker([&]{interrupted=generate(slow,&during);});
        std::this_thread::sleep_for(std::chrono::milliseconds(2));during.store(true);worker.join();
        check(interrupted.cancelled,"in-flight cancellation ignored");
        for(const auto& lod:interrupted.lods)check(lod.vertices.empty()&&lod.indices.empty(),"partial LOD escaped cancellation");
        std::string error;const std::string path=std::string(argv[1])+"/meteorite.glb";
        check(saveModel(first,path,error),error.c_str());const auto bytes=read(path);
        check(word(bytes,0)==0x46546c67&&word(bytes,4)==2&&word(bytes,8)==bytes.size(),"invalid GLB header");
        const auto jsonSize=word(bytes,12);check(word(bytes,16)==0x4e4f534a,"missing JSON chunk");
        const auto doc=nlohmann::json::parse(bytes.substr(20,jsonSize));
        check(doc["meshes"].size()==3&&doc["scenes"][0]["nodes"].size()==1,"LOD meshes drawn together");
        check(doc["nodes"][0]["extensions"]["MSFT_lod"]["ids"].size()==2,"missing LOD links");
        check(!doc.contains("images")&&doc["extras"]["units"]=="metres","unexpected external material");
        const auto binOffset=20+jsonSize;check(word(bytes,binOffset+4)==0x004e4942,"missing BIN chunk");
        for(const auto& view:doc["bufferViews"])
            check(view["byteOffset"].get<std::size_t>()+view["byteLength"].get<std::size_t>()<=word(bytes,binOffset),"buffer view exceeds binary");
        auto broken=first;broken.lods[0].indices[0]=999999999;
        check(!saveModel(broken,path,error)&&read(path)==bytes,"bad export replaced previous model");
        check(!saveModel(aborted,path,error)&&read(path)==bytes,"cancelled export replaced model");
        Params detailed;const auto begin=std::chrono::steady_clock::now();auto full=generate(detailed);geometry(full);
        std::cout<<"PASS meteorite: deterministic 3 LODs, shared fields, closed connected outward geometry, bounds, cancellation and atomic GLB (default "
            <<full.lods[0].indices.size()/3<<" triangles; "
            <<std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count()<<" s including validation)\n";
        check(saveModel(full,std::string(argv[1])+"/meteorite_default.glb",error),error.c_str());
        return 0;
    }
    catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
