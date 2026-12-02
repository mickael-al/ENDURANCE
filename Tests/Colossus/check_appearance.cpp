#include "ColossusAppearance.hpp"
#include <iostream>
#include <stdexcept>

using namespace EnduranceColossus;
namespace
{
void require(bool value,const char* why) { if(!value) throw std::runtime_error(why); }
ProceduralTerrain::MeshHandle mesh(int x,int y,int z,unsigned lod=0)
{
    ProceduralTerrain::MeshHandle result;
    result.slot=1;result.generation=1;result.vertexCount=3;
    result.baseChunkCoordinate={{x,y,z}};result.extent=float(64u<<lod);result.lod=lod;
    // Deliberately unusable rounded mirror: sampling and spawn must reconstruct
    // the same precise lattice origin, including far from the world origin.
    result.origin={{0,0,0}};
    return result;
}
}
int main()
{
    try
    {
        std::vector<ProceduralTerrain::MeshHandle> meshes{mesh(50,5,50),mesh(20,0,20),mesh(50,-10,50),mesh(100,0,100)};
        auto candidates=appearanceCandidates(meshes,{},500,2000,8000);
        require(candidates.size()==1,"Distance gate or vertical-column deduplication failed.");
        require(candidates[0].centre.x==3232 && candidates[0].centre.z==3232,"Candidate did not use precise resident origin.");
        require(candidates[0].yaw<0,"Creature does not initially walk inward from distant appearance.");
        meshes.push_back(mesh(75,-30,65));
        candidates=appearanceCandidates(meshes,{},500,2000,8000);
        require(candidates.size()==2 && candidates[0].distanceSquared>candidates[1].distanceSquared,
                "Seabed excluded or farthest-first candidate order changed.");
        require(appearanceCandidates(meshes,{},500,2000,8000,1).size()==1,"Spawn work budget was exceeded.");
        require(appearanceCandidates(meshes,{},500,8000,2000).empty(),"Invalid streaming radius produced candidates.");
        const glm::dvec3 farOrigin(1.e9,0,-1.e9);
        auto distant=appearanceCandidates({mesh(15625050,-30,-15624950)},farOrigin,500,2000,8000);
        require(distant.size()==1 && distant[0].centre.x-farOrigin.x==3232,"Far-world spawn precision was lost.");
        require(appearanceLod(0,1300,1000)==0 && appearanceLod(1,1300,1000)==1,"Near LOD hysteresis failed.");
        require(appearanceLod(1,3100,1000)==1 && appearanceLod(2,3100,1000)==2,"Far LOD hysteresis failed.");
        require(appearanceLod(2,0,1000)==0 && appearanceLod(0,10000,1000)==2,"Large camera move left stale LOD.");
    }
    catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n';return 1; }
    std::cout<<"PASS appearance: loaded geometry candidates, farthest-first, marine, budget, large world, LOD hysteresis\n";
}
