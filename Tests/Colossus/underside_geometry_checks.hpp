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
using SoleOutlines=std::array<std::array<float,8>,C::LegCount>;
SoleOutlines measureSoleOutlines(const C::Colossus& asset,const C::Mesh& mesh,
    const std::array<glm::vec3,C::LegCount>& soles)
{
    SoleOutlines outlines{};
    std::vector<int> legForBone(asset.bones.size(),-1);
    for(std::size_t leg=0;leg<asset.legs.size();++leg) legForBone[asset.legs[leg].joints[2]]=int(leg);
    const auto footOf=[&](const C::Vertex& v) {
        for(unsigned i=0;i<4;++i)
            if(v.weights[i]>.99999f && legForBone[v.joints[i]]>=0) return legForBone[v.joints[i]];
        return -1;
    };
    const auto cross=[](glm::vec2 a,glm::vec2 b){return a.x*b.y-a.y*b.x;};
    for(std::size_t triangle=0;triangle<mesh.indices.size();triangle+=3)
    {
        const auto& a=mesh.vertices[mesh.indices[triangle]];
        const auto& b=mesh.vertices[mesh.indices[triangle+1]];
        const auto& c=mesh.vertices[mesh.indices[triangle+2]];
        const int leg=footOf(a);
        if(leg<0 || footOf(b)!=leg || footOf(c)!=leg) continue;
        const glm::vec2 centre(soles[leg].x,soles[leg].z);
        const glm::vec2 points[]{glm::vec2(a.position.x,a.position.z)-centre,
            glm::vec2(b.position.x,b.position.z)-centre,glm::vec2(c.position.x,c.position.z)-centre};
        for(unsigned direction=0;direction<8;++direction)
        {
            const float angle=float(direction)*.7853981634f;
            const glm::vec2 ray(std::cos(angle),std::sin(angle));
            for(unsigned edge=0;edge<3;++edge)
            {
                const auto start=points[edge],delta=points[(edge+1)%3]-start;
                const float denominator=cross(delta,ray);
                if(std::abs(denominator)<1e-12f) continue;
                const float t=-cross(start,ray)/denominator;
                if(t<0 || t>1) continue;
                outlines[leg][direction]=std::max(outlines[leg][direction],glm::dot(start+delta*t,ray));
            }
        }
    }
    for(const auto& outline:outlines) for(float radius:outline)
        require(radius>0,"Cannot measure a generated foot's projected outline");
    return outlines;
}
void checkUnderside(const C::Colossus& asset)
{
    C::Pose rest;require(C::restPose(asset,rest),"Cannot evaluate underside rest pose");
    std::array<glm::vec3,C::LegCount> soles{};
    for(std::size_t leg=0;leg<soles.size();++leg)
        soles[leg]=glm::vec3(rest.global[asset.legs[leg].joints[2]]*glm::vec4(asset.legs[leg].footOffset,1));
    const float radius=glm::length(glm::vec2(soles[0].x,soles[0].z))/(1.0f+asset.params.legSplay);
    unsigned tested=0;
    for(std::size_t lod=0;lod<C::LodCount;++lod)
    {
        // A shallow recess is below a voxel at coarse smoke-test resolutions.
        // The shipping 512/256/128 LODs must all preserve it.
        if(asset.statistics.resolutions[lod]<128) continue;
        const auto& mesh=asset.lods[lod];
        const auto outlines=measureSoleOutlines(asset,mesh,soles);
        std::vector<UndersideProbe> probes;
        constexpr std::size_t footProbeCount=25,outerRingFirst=17;
        for(std::size_t leg=0;leg<soles.size();++leg)
        {
            const auto& sole=soles[leg];
            probes.push_back({{sole.x,sole.z}});
            // Three annular rings distinguish full sole relief from a central
            // hole surrounded by the previous broad, flat contact plate. Use
            // actual local outlines so valid chips do not move probes outside.
            for(float fraction:{.72f,.82f,.90f}) for(unsigned point=0;point<8;++point)
            {
                const float angle=float(point)*.7853981634f;
                probes.push_back({glm::vec2(sole.x,sole.z)+glm::vec2(std::cos(angle),std::sin(angle))*(outlines[leg][point]*fraction)});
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
        double smallestAnnulusRelief=smallestDepth;
        for(std::size_t leg=0;leg<soles.size();++leg)
        {
            const auto first=leg*footProbeCount;
            double rimHeight=0;
            unsigned lowerRimSamples=0;
            for(std::size_t point=outerRingFirst;point<footProbeCount;++point)
            {
                rimHeight+=probes[first+point].height/8.0;
                lowerRimSamples+=probes[first].height>probes[first+point].height+radius*.008;
            }
            const double depth=probes[first].height-rimHeight;
            smallestDepth=std::min(smallestDepth,depth);
            require(depth>radius*.012 && lowerRimSamples>=6,
                "LOD"+std::to_string(lod)+" foot"+std::to_string(leg)+" lost its concave sole (depth/R="+
                std::to_string(depth/radius)+")");
            double mean=0,meanX=0,meanZ=0,xx=0,zz=0,xz=0,xy=0,zy=0;
            double lowestAnnulus=probes[first+1].height;
            for(std::size_t point=1;point<footProbeCount;++point)
            {
                const auto& sample=probes[first+point];
                const double x=sample.xz.x-soles[leg].x,z=sample.xz.y-soles[leg].z;
                mean+=sample.height/24.0;meanX+=x/24.0;meanZ+=z/24.0;
                lowestAnnulus=std::min(lowestAnnulus,sample.height);
            }
            for(std::size_t point=1;point<footProbeCount;++point)
            {
                const auto& sample=probes[first+point];
                const double x=sample.xz.x-soles[leg].x-meanX,z=sample.xz.y-soles[leg].z-meanZ;
                xx+=x*x;zz+=z*z;xz+=x*z;xy+=x*(sample.height-mean);zy+=z*(sample.height-mean);
            }
            const double determinant=xx*zz-xz*xz;
            require(determinant>1e-20,"Cannot fit a plane to the generated sole annulus");
            const double slopeX=(xy*zz-zy*xz)/determinant,slopeZ=(zy*xx-xy*xz)/determinant;
            // Subtract a fitted plane: simply tilting the old flat annulus must
            // not satisfy the relief regression.
            double minResidual=1e30,maxResidual=-1e30,minOuter=1e30,maxOuter=-1e30;
            unsigned raisedSamples=0;
            for(std::size_t point=1;point<footProbeCount;++point)
            {
                const auto& sample=probes[first+point];
                const double residual=sample.height-mean-slopeX*(sample.xz.x-soles[leg].x-meanX)-
                    slopeZ*(sample.xz.y-soles[leg].z-meanZ);
                minResidual=std::min(minResidual,residual);maxResidual=std::max(maxResidual,residual);
                raisedSamples+=sample.height>lowestAnnulus+radius*.003;
                if(point>=outerRingFirst)
                { minOuter=std::min(minOuter,residual);maxOuter=std::max(maxOuter,residual); }
            }
            const double annulusRelief=maxResidual-minResidual;
            smallestAnnulusRelief=std::min(smallestAnnulusRelief,annulusRelief);
            require(annulusRelief>radius*.006 && maxOuter-minOuter>radius*.004 && raisedSamples>=6,
                "LOD"+std::to_string(lod)+" foot"+std::to_string(leg)+" has a nearly planar sole annulus");
            for(std::size_t point=0;point<footProbeCount;++point) for(unsigned corner=0;corner<3;++corner)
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
            <<"; minimum annulus relief/R "<<smallestAnnulusRelief/radius
            <<"; central belly relief/R "<<(highest-lowest)/radius<<'\n';
        ++tested;
    }
    if(tested) std::cout<<"PASS actual concave soles, rigid cavity roofs and broad underbelly relief\n";
}
