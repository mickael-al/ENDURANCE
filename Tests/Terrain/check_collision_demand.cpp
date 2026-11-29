#include "ProceduralTerrainCollisionDemand.hpp"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ProceduralTerrain;
namespace {
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }
void covered(const std::vector<CollisionCell>& demand, const glm::vec3& a,
    const glm::vec3& b, float radius = 2.72f, float spacing = 1.0f, unsigned cells = 64)
{
    std::vector<CollisionCell> query;
    require(appendCollisionCorridor(query,a,b,radius,1.7f,spacing,cells),"Query was truncated");
    for (const auto& cell : query)
        require(std::find(demand.begin(),demand.end(),cell)!=demand.end(),"Ready query escaped requested corridor");
}
}
int main()
{
    try {
        CollisionInterest interest;
        interest.feet={-1,0,-1};interest.capsuleRadius=.22f;interest.velocity={40,0,0};
        auto demand=characterCollisionDemand(interest,1,64);
        covered(demand,interest.feet,interest.feet+glm::vec3(40,0,0));
        require(demand.size()<=MaximumCharacterCollisionCells,"40 m/s expanded a full sphere");
        interest.velocity={110,0,0};interest.hasAnchor=true;interest.anchor={-120,64,-1};
        demand=characterCollisionDemand(interest,1,64);
        covered(demand,interest.feet,interest.feet+glm::vec3(96,0,0));
        covered(demand,interest.anchor,interest.anchor,.5f);
        require(demand.size()<=MaximumCharacterCollisionCells,"Fast travel exceeded metadata cap");
        CollisionInterest still=interest;still.velocity={0,0,0};still.hasAnchor=false;
        const auto support=characterCollisionDemand(still,1,64);
        require(std::equal(support.begin(),support.end(),demand.begin()),"Future travel displaced current support priority");
        still.hasAim=true;still.aimOrigin={-4,20,-1};still.aimEnd={116,20,-1};
        demand=characterCollisionDemand(still,1,16);
        covered(demand,still.aimOrigin,still.aimEnd,.5f,1,16);
        require(demand.size()<=MaximumCharacterCollisionCells,"Aimed grapple exceeded metadata cap");
        std::vector<CollisionCell> current;
        appendCollisionCorridor(current,still.feet,still.feet,still.capsuleRadius+3,still.capsuleHeight,1,16);
        require(std::equal(current.begin(),current.end(),demand.begin()),"Aimed grapple displaced support priority");
        interest.feet={15,15,15};interest.velocity={67,0,67};interest.hasAnchor=false;
        demand=characterCollisionDemand(interest,1,16);
        covered(demand,interest.feet,interest.feet+interest.velocity,2.72f,1,16);
        require(demand.size()<80,"Diagonal travel requested a full bounding volume");
        std::vector<CollisionCell> negative;
        require(appendCollisionCorridor(negative,{-1,1,-1},{-1,1,-1},.22f,1.7f,1,64),"Negative query rejected");
        require(negative==std::vector<CollisionCell>{{-64,0,-64}},"Negative lattice rounded toward zero");
        std::vector<CollisionCell> bounded;
        require(!appendCollisionCorridor(bounded,{0,0,0},{30,30,30},4,5,1,16,5) && bounded.size()==5,
                "Truncated corridor was accepted as complete");
        std::vector<CollisionCell> invalid;
        require(!appendCollisionCorridor(invalid,{0,0,0},{0,0,0},std::numeric_limits<float>::quiet_NaN(),1.7f,1,64),
                "NaN radius passed fast-math validation");
        require(!appendCollisionCorridor(invalid,{0,0,0},{std::numeric_limits<float>::infinity(),0,0},.22f,1.7f,1,64),
                "Infinite endpoint passed fast-math validation");
        require(!appendCollisionCorridor(invalid,{0,0,0},{0,0,0},.22f,1.7f,1,UINT32_MAX),
                "Invalid lattice width overflowed conversion");
        std::cout<<"PASS collision demand: 40/110 m/s, readiness padding, negative lattice, anchor, bounded diagonal and invalid input\n";
    } catch (const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
