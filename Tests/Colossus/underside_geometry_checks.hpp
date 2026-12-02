// Included inside check_core.cpp's private test namespace. These probes inspect
// the extracted mesh, not the scalar-field implementation.
struct UndersideProbe
{
    glm::vec2 xz;
    double height=std::numeric_limits<double>::infinity();
    std::size_t triangle=std::numeric_limits<std::size_t>::max();
};
void sampleUnderside(const C::Mesh& mesh,std::vector<UndersideProbe>& probes)
{
    for(std::size_t triangle=0;triangle<mesh.indices.size();triangle+=3)
    {
        const glm::dvec3 a(mesh.vertices[mesh.indices[triangle]].position);
        const glm::dvec3 b(mesh.vertices[mesh.indices[triangle+1]].position);
        const glm::dvec3 c(mesh.vertices[mesh.indices[triangle+2]].position);
        if(glm::cross(b-a,c-a).y>=0) continue;
        const double denominator=(b.z-c.z)*(a.x-c.x)+(c.x-b.x)*(a.z-c.z);
        if(std::abs(denominator)<1e-20) continue;
        const double minX=std::min({a.x,b.x,c.x}),maxX=std::max({a.x,b.x,c.x});
        const double minZ=std::min({a.z,b.z,c.z}),maxZ=std::max({a.z,b.z,c.z});
        for(auto& probe:probes)
        {
            if(probe.xz.x<minX || probe.xz.x>maxX || probe.xz.y<minZ || probe.xz.y>maxZ) continue;
            const double u=((b.z-c.z)*(probe.xz.x-c.x)+(c.x-b.x)*(probe.xz.y-c.z))/denominator;
            const double v=((c.z-a.z)*(probe.xz.x-c.x)+(a.x-c.x)*(probe.xz.y-c.z))/denominator;
            if(u< -1e-8 || v< -1e-8 || u+v>1.0+1e-8) continue;
            const double height=u*a.y+v*b.y+(1.0-u-v)*c.y;
            if(height<probe.height) { probe.height=height;probe.triangle=triangle; }
        }
    }
    for(const auto& probe:probes)
        require(probe.triangle!=std::numeric_limits<std::size_t>::max(),"An underside mesh probe missed the closed body");
}
void checkUnderside(const C::Colossus& asset)
{
    C::Pose rest;require(C::restPose(asset,rest),"Cannot evaluate underside rest pose");
    std::array<glm::vec3,C::LegCount> soles{};
    for(std::size_t leg=0;leg<soles.size();++leg)
        soles[leg]=glm::vec3(rest.global[asset.legs[leg].joints[2]]*glm::vec4(asset.legs[leg].footOffset,1));
    const float radius=glm::length(glm::vec2(soles[0].x,soles[0].z))/(1.0f+asset.params.legSplay);
    const float thickness=radius*asset.params.legThickness/asset.params.baseRadius;
    unsigned tested=0;
    for(std::size_t lod=0;lod<C::LodCount;++lod)
    {
        // A shallow recess is below a voxel at coarse smoke-test resolutions.
        // The shipping 512/256/128 LODs must all preserve it.
        if(asset.statistics.resolutions[lod]<128) continue;
        const auto& mesh=asset.lods[lod];
        std::vector<UndersideProbe> probes;
        for(const auto& sole:soles)
        {
            probes.push_back({{sole.x,sole.z}});
            for(unsigned point=0;point<8;++point)
            {
                const float angle=float(point)*.7853981634f;
                probes.push_back({glm::vec2(sole.x,sole.z)+glm::vec2(std::cos(angle),std::sin(angle))*(thickness*1.4f)});
            }
        }
        const auto bellyFirst=probes.size();
        probes.push_back({{0,0}});
        // Bounded central samples stay away from the six root attachments.
        for(float fraction:{.24f,.40f}) for(unsigned point=0;point<8;++point)
        {
            const float angle=float(point)*.7853981634f;
            probes.push_back({glm::vec2(std::cos(angle),std::sin(angle))*(radius*fraction)});
        }
        sampleUnderside(mesh,probes);
        double smallestDepth=std::numeric_limits<double>::infinity();
        for(std::size_t leg=0;leg<soles.size();++leg)
        {
            const auto first=leg*9;
            double rimHeight=0;
            unsigned lowerRimSamples=0;
            for(std::size_t point=1;point<9;++point)
            {
                rimHeight+=probes[first+point].height/8.0;
                lowerRimSamples+=probes[first].height>probes[first+point].height+radius*.008;
            }
            const double depth=probes[first].height-rimHeight;
            smallestDepth=std::min(smallestDepth,depth);
            require(depth>radius*.012 && lowerRimSamples>=6,
                "LOD"+std::to_string(lod)+" foot"+std::to_string(leg)+" lost its concave sole (depth/R="+
                std::to_string(depth/radius)+")");
            for(std::size_t point=0;point<9;++point) for(unsigned corner=0;corner<3;++corner)
            {
                const auto& v=mesh.vertices[mesh.indices[probes[first+point].triangle+corner]];
                float footWeight=0;
                for(unsigned influence=0;influence<4;++influence)
                    if(v.joints[influence]==asset.legs[leg].joints[2]) footWeight+=v.weights[influence];
                require(footWeight>.99999f,"A cavity roof or supporting rim fails to follow its foot bone");
            }
        }
        double lowest=probes[bellyFirst].height,highest=lowest;
        for(std::size_t i=bellyFirst+1;i<probes.size();++i)
        { lowest=std::min(lowest,probes[i].height);highest=std::max(highest,probes[i].height); }
        require(highest-lowest>radius*.035,"The central underside regressed to a nearly planar slab");
        std::cout<<"LOD"<<lod<<" minimum sole cavity depth/R "<<smallestDepth/radius
            <<"; central belly relief/R "<<(highest-lowest)/radius<<'\n';
        ++tested;
    }
    if(tested) std::cout<<"PASS actual concave soles, rigid cavity roofs and broad underbelly relief\n";
}
