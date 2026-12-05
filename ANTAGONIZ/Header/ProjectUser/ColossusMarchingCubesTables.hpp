#ifndef ENDURANCE_COLOSSUS_MARCHING_CUBES_TABLES_HPP
#define ENDURANCE_COLOSSUS_MARCHING_CUBES_TABLES_HPP
#include <array>
#include <cstddef>
#include <cstdint>
namespace EnduranceColossus::MarchingCubes
{
namespace Source
{
    // Eric Lengyel's original table data, under ThirdParty/transvoxel/LICENSE.
    // This local regular-cell adapter is copied from the terrain table packing;
    // there is deliberately no dependency on ProceduralTerrain code or shaders.
    #include "../../../ThirdParty/transvoxel/Transvoxel.cpp"
}
constexpr std::uint32_t Stride=5;
using PackedTables=std::array<std::uint32_t,256*Stride>;
inline PackedTables makePackedTables()
{
    PackedTables result{};
    for(std::uint32_t c=0;c<256;++c)
    {
        const auto& cell=Source::regularCellData[Source::regularCellClass[c]];
        const auto count=3u*std::uint32_t(cell.GetTriangleCount());
        const auto base=c*Stride;
        result[base]=count;
        for(std::uint32_t i=0;i<count;++i)
            result[base+1+i/4]|=(Source::regularVertexData[c][cell.vertexIndex[i]]&255u)<<((i%4)*8);
    }
    return result;
}
}
#endif
