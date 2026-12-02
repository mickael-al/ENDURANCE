#include "ProceduralColossusExport.hpp"
#include <cstring>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
float number(const std::string& value)
{
    std::size_t end=0;
    const float result=std::stof(value,&end);
    std::uint32_t bits=0; std::memcpy(&bits,&result,sizeof(bits));
    if(end!=value.size() || (bits&0x7f800000u)==0x7f800000u)
        throw std::runtime_error("Expected a finite number: "+value);
    return result;
}
long long integer(const std::string& value)
{
    std::size_t end=0; const auto result=std::stoll(value,&end);
    if(end!=value.size()) throw std::runtime_error("Expected an integer: "+value);
    return result;
}
void help()
{
    std::cout << "ENDURANCE stone colossus: three skinned LODs, metres, Y up.\n"
        "Usage: endurance_colossus_bake --output colossus.glb [options]\n"
        "  --seed N              Deterministic shape seed\n"
        "  --height X            Full height in metres (default 1)\n"
        "  --resolution N        Finest grid resolution, 32..112 (default 64)\n"
        "  --body-length X       Body length in anatomical reference units\n"
        "  --body-width X        Body width in anatomical reference units\n"
        "  --leg-thickness X     Limb radius in anatomical reference units\n"
        "  --mountain-height X   Mountain height in anatomical reference units\n"
        "  --head-length X       Rock overhang length\n"
        "  --strata-scale X      Geological layer frequency\n"
        "  --fractures X         Fracture relief strength\n"
        "  --erosion X           Surface irregularity strength\n"
        "The same bounded parameters and generator are used by the editor.\n"
        "LOD0 is the default glTF scene; LOD1 and LOD2 share its skeleton.\n"
        "No files are written without --output.\n";
}
}

int main(int argc,char** argv)
{
    try
    {
        EnduranceColossus::Params params;
        std::string output;
        for(int i=1;i<argc;++i)
        {
            const std::string key=argv[i];
            if(key=="--help" || key=="-h") { help(); return 0; }
            if(i+1==argc) throw std::runtime_error("Missing value for "+key);
            const std::string value=argv[++i];
            if(key=="--output") output=value;
            else if(key=="--seed")
            {
                const auto seed=integer(value);
                if(seed<0 || seed>4294967295ll) throw std::runtime_error("Seed must fit uint32.");
                params.seed=static_cast<std::uint32_t>(seed);
            }
            else if(key=="--resolution")
            {
                const auto resolution=integer(value);
                if(resolution<(std::numeric_limits<int>::min)() || resolution>(std::numeric_limits<int>::max)())
                    throw std::runtime_error("Resolution outside integer range.");
                params.resolution=static_cast<int>(resolution);
            }
            else if(key=="--height") params.height=number(value);
            else if(key=="--body-length") params.bodyLength=number(value);
            else if(key=="--body-width") params.bodyWidth=number(value);
            else if(key=="--leg-thickness") params.legThickness=number(value);
            else if(key=="--mountain-height") params.mountainHeight=number(value);
            else if(key=="--head-length") params.headLength=number(value);
            else if(key=="--strata-scale") params.strataScale=number(value);
            else if(key=="--fractures") params.fractureStrength=number(value);
            else if(key=="--erosion") params.erosionStrength=number(value);
            else throw std::runtime_error("Unknown option: "+key);
        }
        if(output.empty()) { help(); return 2; }
        const auto asset=EnduranceColossus::generate(params);
        std::string error;
        if(!EnduranceColossus::saveModel(asset,output,error)) throw std::runtime_error(error);
        std::cout<<output<<": height "<<asset.params.height<<" m, "<<asset.bones.size()<<" bones; triangles";
        for(std::size_t i=0;i<EnduranceColossus::LodCount;++i)
            std::cout<<" LOD"<<i<<'='<<asset.lods[i].indices.size()/3;
        std::cout<<"; generation "<<std::fixed<<std::setprecision(1)<<asset.statistics.generationMilliseconds<<" ms\n";
        return 0;
    }
    catch(const std::exception& error)
    { std::cerr<<"Colossus export failed: "<<error.what()<<'\n'; return 1; }
}
