#ifndef ENDURANCE_COLOSSUS_PREVIEW_CAPTURE_HPP
#define ENDURANCE_COLOSSUS_PREVIEW_CAPTURE_HPP
#include "StoneColossusPreview.hpp"
namespace ColossusTests
{
inline EnduranceColossus::Colossus soleDetail(const EnduranceColossus::Colossus& asset,std::size_t leg)
{
    // Diagnostic crop only: retain exact generated vertices, indices and skin.
    // A tight bound lets the existing preview camera inspect one sole without
    // changing production camera controls or the exported full-body asset.
    EnduranceColossus::Colossus detail;
    detail.params=asset.params;detail.bones=asset.bones;detail.legs=asset.legs;
    detail.boundsMin=glm::vec3(std::numeric_limits<float>::max());
    detail.boundsMax=glm::vec3(-std::numeric_limits<float>::max());
    const auto foot=asset.legs.at(leg).joints[2];
    for(std::size_t lod=0;lod<EnduranceColossus::LodCount;++lod)
    {
        const auto& source=asset.lods[lod];auto& destination=detail.lods[lod];
        std::vector<std::uint32_t> remap(source.vertices.size(),std::numeric_limits<std::uint32_t>::max());
        const auto belongs=[&](std::uint32_t index) {
            const auto& v=source.vertices[index];float weight=0;
            for(unsigned i=0;i<4;++i) if(v.joints[i]==foot) weight+=v.weights[i];
            return weight>.99999f;
        };
        for(std::size_t triangle=0;triangle<source.indices.size();triangle+=3)
        {
            if(!belongs(source.indices[triangle]) || !belongs(source.indices[triangle+1]) ||
               !belongs(source.indices[triangle+2])) continue;
            for(unsigned corner=0;corner<3;++corner)
            {
                const auto index=source.indices[triangle+corner];auto& mapped=remap[index];
                if(mapped==std::numeric_limits<std::uint32_t>::max())
                {
                    mapped=std::uint32_t(destination.vertices.size());
                    destination.vertices.push_back(source.vertices[index]);
                    detail.boundsMin=glm::min(detail.boundsMin,source.vertices[index].position);
                    detail.boundsMax=glm::max(detail.boundsMax,source.vertices[index].position);
                }
                destination.indices.push_back(mapped);
            }
        }
    }
    return detail;
}
inline void capture(const EnduranceColossus::Colossus& asset)
{
    const char* configured=std::getenv("ENDURANCE_COLOSSUS_CAPTURE_DIR");
    if(!configured || !*configured) return;
    const std::filesystem::path folder=configured;
    std::filesystem::create_directories(folder);
    EnduranceColossus::Pose rest;
    if(!EnduranceColossus::restPose(asset,rest)) throw std::runtime_error("Capture rest pose failed");
    EnduranceColossus::StoneColossusPreview preview;
    if(!preview.upload(asset)) throw std::runtime_error("Capture upload: "+preview.error());
    EnduranceColossus::PreviewSettings view;
    view.width=1200; view.height=1000; view.yaw=40; view.pitch=16;
    const auto save=[&](const char* name,const EnduranceColossus::Pose& pose) {
        if(!preview.render(view,pose)) throw std::runtime_error("Capture render: "+preview.error());
        glBindBuffer(GL_PIXEL_PACK_BUFFER,0); glPixelStorei(GL_PACK_ALIGNMENT,1);
        glPixelStorei(GL_PACK_ROW_LENGTH,0); glPixelStorei(GL_PACK_SKIP_PIXELS,0); glPixelStorei(GL_PACK_SKIP_ROWS,0);
        std::vector<std::uint8_t> pixels(std::size_t(view.width)*view.height*4);
        glGetTextureImage(preview.texture(),0,GL_RGBA,GL_UNSIGNED_BYTE,GLsizei(pixels.size()),pixels.data());
        std::ofstream output(folder/(std::string(name)+".ppm"),std::ios::binary);
        output<<"P6\n"<<view.width<<' '<<view.height<<"\n255\n";
        for(int y=view.height-1;y>=0;--y) for(int x=0;x<view.width;++x)
            output.write(reinterpret_cast<const char*>(pixels.data()+(std::size_t(y)*view.width+x)*4),3);
        if(!output) throw std::runtime_error("Cannot write capture");
    };
    save("colossus-default-lod0",rest);
    view.lod=2; save("colossus-default-lod2",rest);
    view.lod=0; view.yaw=-140; save("colossus-rear-lod0",rest);
    view.yaw=40; view.pitch=73; view.showGround=false; save("colossus-top-lod0",rest);
    view.pitch=-18; save("colossus-underside-lod0",rest);
    view.pitch=-80; view.distance=2.65f; view.width=1600; view.height=1400;
    view.sunElevation=2; view.exposure=1.3f; save("colossus-bottom-lod0",rest);
    view.normals=true; save("colossus-bottom-normals-lod0",rest);
    view.normals=false; view.distance=2.8f; view.width=1200; view.height=1000;
    view.sunElevation=45; view.exposure=.95f;
    view.pitch=16; view.showGround=true; view.showBones=true;
    const auto ankle=asset.legs[1].joints[2];
    EnduranceColossus::Pose posed;
    if(!EnduranceColossus::solveLegPose(asset,1,glm::vec3(rest.global[ankle][3])+glm::vec3(0,.07f,.05f)*asset.params.height,posed))
        throw std::runtime_error("Capture IK failed");
    save("colossus-ik-skeleton",posed);
    const auto detail=soleDetail(asset,1);
    if(!preview.upload(detail)) throw std::runtime_error("Sole detail upload: "+preview.error());
    view.showGround=false;view.showBones=false;view.pitch=-50;view.yaw=35;
    view.distance=2.8f;view.sunElevation=2;view.exposure=1.3f;
    save("colossus-sole-detail-lod0",rest);
    view.normals=true;save("colossus-sole-detail-normals-lod0",rest);
    std::cout<<"PASS actual generated-mesh captures: LOD0/LOD2, rear, top, underside, direct bottom, sole detail and IK\n"<<std::flush;
}
}
#endif
