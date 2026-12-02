#ifndef ENDURANCE_COLOSSUS_PREVIEW_CAPTURE_HPP
#define ENDURANCE_COLOSSUS_PREVIEW_CAPTURE_HPP
#include "StoneColossusPreview.hpp"
namespace ColossusTests
{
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
    std::cout<<"PASS actual generated-mesh captures: LOD0/LOD2, rear, top, underside, direct bottom and IK\n"<<std::flush;
}
}
#endif
