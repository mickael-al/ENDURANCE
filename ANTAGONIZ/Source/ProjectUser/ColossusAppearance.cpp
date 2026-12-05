#include "ColossusAppearance.hpp"
#include "ProceduralTerrainResidentSurface.hpp"
#include <algorithm>
#include <cmath>

namespace EnduranceColossus
{
std::vector<AppearanceCandidate> appearanceCandidates(
    const std::vector<ProceduralTerrain::MeshHandle>& meshes,
    const glm::dvec3& observer,double radius,double minimumDistance,
    double maximumDistance,unsigned maximumCandidates)
{
    std::vector<AppearanceCandidate> candidates;
    if(maximumCandidates==0 || maximumDistance<=minimumDistance || radius<=0.0)
        return candidates;
    candidates.reserve(meshes.size());
    const double min2=minimumDistance*minimumDistance,max2=maximumDistance*maximumDistance;
    for(const auto& mesh:meshes)
    {
        if(mesh.vertexCount==0 || mesh.extent<=0.0f) continue;
        // Y is deliberately not a support estimate. Marine columns may have
        // their seabed far below the observer and are valid candidates too.
        const auto origin=ProceduralTerrain::residentMeshOrigin(mesh);
        const glm::dvec3 p(origin.x+double(mesh.extent)*.5,0.0,
                           origin.z+double(mesh.extent)*.5);
        const glm::dvec2 toward(observer.x-p.x,observer.z-p.z);
        const double distance2=glm::dot(toward,toward);
        if(distance2<min2 || distance2>max2) continue;
        candidates.push_back({p,static_cast<float>(std::atan2(toward.x,toward.y)),distance2});
    }
    std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b)
    {
        if(a.distanceSquared!=b.distanceSquared) return a.distanceSquared>b.distanceSquared;
        if(a.centre.x!=b.centre.x) return a.centre.x<b.centre.x;
        return a.centre.z<b.centre.z;
    });
    std::vector<AppearanceCandidate> result;
    result.reserve(maximumCandidates);
    const double separation2=std::pow((std::max)(16.0,radius*.35),2.0);
    for(const auto& candidate:candidates)
    {
        const bool duplicate=std::any_of(result.begin(),result.end(),[&](const auto& accepted)
        {
            const auto delta=candidate.centre-accepted.centre;
            return glm::dot(delta,delta)<separation2;
        });
        if(!duplicate) result.push_back(candidate);
        if(result.size()==maximumCandidates) break;
    }
    return result;
}

unsigned appearanceLod(unsigned previous,double distance,float height)
{
    const double near=(std::max)(1.0,double(height))*1.25;
    const double far=(std::max)(1.0,double(height))*3.0;
    previous=(std::min)(previous,2u);
    if(previous==0 && distance<near*1.1) return 0;
    if(previous==2 && distance>far*.9) return 2;
    if(distance<near*.9) return 0;
    if(distance>far*1.1) return 2;
    return 1;
}
}
