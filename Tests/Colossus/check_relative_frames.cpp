#include "check_relative_frames_fixture.hpp"
#include "CameraRelativeModelFrame.hpp"
#include <iostream>
#include <string>

namespace
{
void require(bool condition,const char* message)
{ if(!condition) throw std::runtime_error(message); }
glm::dmat4 trs(glm::dvec3 position,glm::quat rotation=glm::quat(1,0,0,0),glm::vec3 scale=glm::vec3(1))
{ return glm::translate(glm::dmat4(1),position)*glm::mat4_cast(glm::dquat(rotation))*glm::scale(glm::dmat4(1),glm::dvec3(scale)); }
glm::dmat4 local(const Ge::GObject& object)
{ return trs(glm::dvec3(object.localPosition),object.localRotation,object.localScale); }
struct Header
{
    glm::mat4 model{1},modelView{1};
    glm::vec4 origin{0}; glm::uvec4 counts{0};
};
static_assert(sizeof(Header)==160,"GPU layout mismatch in fixture.");
Header header(const Ge::CameraRelativeModelFrame& frame)
{
    const auto& bytes=RelativeFramesFixture::buffers.at(frame.buffer());
    require(bytes.size()>=sizeof(Header),"Incomplete frame upload.");
    Header result; std::memcpy(&result,bytes.data(),sizeof result); return result;
}
void close(glm::dvec3 a,glm::dvec3 b,double tolerance,const char* message)
{ require(glm::length(a-b)<tolerance,message); }
void close(const glm::mat4& a,const glm::mat4& b,float tolerance,const char* message)
{
    for(unsigned c=0;c<4;++c) for(unsigned r=0;r<4;++r)
        require(std::abs(a[c][r]-b[c][r])<tolerance,message);
}
struct Scene
{
    Ge::GraphiquePipelineManager pipelines;
    Ge::CameraManager cameras;
    Ge::LightManager lights;
    ptrClass engine{&pipelines,&cameras,&lights};
    Ge::GObject rootA,rootB,modelA,modelB,pivot;
    Ge::Camera camera;
    Ge::Lights key,fill,disabled;
    const glm::dvec3 exactA{1000000.013,1000000.017,1000000.023};
    const glm::dvec3 exactB{1000080.019,1000010.029,999900.031};
    Scene()
    {
        rootA.localPosition=glm::vec3(exactA); rootB.localPosition=glm::vec3(exactB);
        rootA.localRotation=glm::angleAxis(glm::radians(14.f),glm::vec3(0,1,0));
        rootB.localRotation=glm::angleAxis(glm::radians(-32.f),glm::vec3(0,1,0));
        modelA.parent=&rootA; modelA.localPosition={0,.12f,0};
        modelB.parent=&rootB; modelB.localScale={1000,1000,1000};
        pivot.parent=&rootA; pivot.localPosition={0,1.3f,0};
        pivot.localRotation=glm::angleAxis(glm::radians(23.f),glm::vec3(0,1,0));
        camera.parent=&pivot; camera.localPosition={0,.3f,3.7f};
        camera.localRotation=glm::angleAxis(glm::radians(-8.f),glm::vec3(1,0,0));
        cameras.current=&camera;
        key.position={1000002,1000010,1000003}; fill.position={999998,1000001,1000000};
        key.index=0;fill.index=1;disabled.active=false;disabled.index=8;
        lights.lights={&key,&disabled,&fill};
    }
    glm::dmat4 exactCamera() const { return trs(exactA,rootA.localRotation)*local(pivot)*local(camera); }
};
void verifyPublication(Scene& scene,Ge::CameraRelativeModelFrame& a,Ge::CameraRelativeModelFrame& b,const glm::dmat4& camera)
{
    const auto origin=glm::dvec3(camera[3]);
    close(a.cameraOrigin(),origin,1e-8,"Actor A lost the precise camera origin.");
    close(b.cameraOrigin(),origin,1e-8,"Actor B used its own precision offset for the player camera.");
    auto model=trs(scene.exactB,scene.rootB.localRotation)*local(scene.modelB);
    model[3]=glm::dvec4(glm::dvec3(model[3])-origin,1);
    const auto bh=header(b),ah=header(a);
    close(bh.model,glm::mat4(model),1e-5f,"Distant actor model was rounded before subtracting camera.");
    close(bh.modelView,glm::mat4(glm::dmat4(glm::inverse(glm::dmat3(camera)))*model),1e-5f,"Distant actor view matrix drifted.");
    require(ah.origin==bh.origin && bh.counts.x==2 && bh.counts.y==2,"Actors publish incompatible relative lighting headers.");
    const auto& ab=RelativeFramesFixture::buffers.at(a.buffer()); const auto& bb=RelativeFramesFixture::buffers.at(b.buffer());
    require(ab.size()==bb.size() && ab.size()==160+(4*2+2)*16,"Unexpected shadow/light buffer layout.");
    require(std::equal(ab.begin()+160,ab.end(),bb.begin()+160),"Actors disagree on relative shadows or lights.");
    for(auto shadowOrigin:scene.lights.origins) close(shadowOrigin,origin,1e-8,"Shadow matrix used a different view origin.");
    scene.lights.origins.clear();
}
void checkTwoActors(bool reverseRegistration)
{
    Scene scene; Ge::CameraRelativeModelFrame a,b;
    auto initA=[&]{ require(a.initialize(&scene.engine,&scene.modelA,&scene.rootA),"Cannot initialize actor A."); };
    auto initB=[&]{ require(b.initialize(&scene.engine,&scene.modelB,&scene.rootB),"Cannot initialize actor B."); };
    if(reverseRegistration) {initB();initA();} else {initA();initB();}
    a.setAnchorPosition(scene.exactA); b.setAnchorPosition(scene.exactB);
    require(scene.pipelines.renderers.size()==2,"Second actor did not register.");
    const auto owner=scene.pipelines.lighting;
    b.drawRenderer();a.drawRenderer();verifyPublication(scene,a,b,scene.exactCamera());
    const auto bytesA=RelativeFramesFixture::buffers.at(a.buffer()),bytesB=RelativeFramesFixture::buffers.at(b.buffer());
    a.drawRenderer();b.drawRenderer();verifyPublication(scene,a,b,scene.exactCamera());
    require(bytesA==RelativeFramesFixture::buffers.at(a.buffer()) && bytesB==RelativeFramesFixture::buffers.at(b.buffer()),
        "Relative transforms depend on renderer invocation order.");
    require(scene.pipelines.lighting==owner,"Drawing another actor changed deferred lighting ownership.");
    require(a.stats().uploads==2 && b.stats().uploads==2,"Frame publication count changed.");
    Ge::Materials material;material.buffers={11,12,13};b.attach(material);
    require(material.buffers==std::vector<unsigned>({11,12,13,b.buffer()}),"Attaching relative frame damaged skin buffers.");
    // The nearest registered camera ancestor overrides the outer player root.
    Ge::CameraRelativeModelFrame nested;
    require(nested.initialize(&scene.engine,&scene.modelA,&scene.pivot),"Cannot initialize nested camera anchor.");
    const glm::dvec3 exactPivot{1000000.021,1000001.333,1000000.047};
    nested.setAnchorPosition(exactPivot);
    const auto nestedCamera=trs(exactPivot,scene.pivot.getRotation())*local(scene.camera);
    nested.drawRenderer();a.drawRenderer();b.drawRenderer();
    verifyPublication(scene,a,b,nestedCamera);
    close(nested.cameraOrigin(),glm::dvec3(nestedCamera[3]),1e-8,"Closest camera anchor did not win.");
    nested.release();
    a.drawRenderer();b.drawRenderer();verifyPublication(scene,a,b,scene.exactCamera());
    // Removing the deferred lighting owner must switch to a live frame.
    const auto aBuffer=a.buffer(),bBuffer=b.buffer();
    if(owner==aBuffer)
    {
        a.release();require(scene.pipelines.lighting==bBuffer,"No lighting owner replacement after actor A release.");
        b.drawRenderer();require(RelativeFramesFixture::buffers.count(scene.pipelines.lighting)==1,"Lighting refers to a deleted buffer.");
        b.release();
    }
    else
    {
        b.release();require(scene.pipelines.lighting==aBuffer,"No lighting owner replacement after actor B release.");
        a.drawRenderer();close(a.cameraOrigin(),glm::dvec3(scene.exactCamera()[3]),1e-8,"Releasing another actor broke player precision.");
        a.release();
    }
    require(scene.pipelines.lighting==0 && scene.pipelines.renderers.empty(),"Last relative frame leaked scene registration.");
    require(!RelativeFramesFixture::buffers.count(aBuffer) && !RelativeFramesFixture::buffers.count(bBuffer),"Frame buffer leaked.");
    // Repeat initialization on the same address to exercise registry cleanup.
    initA();a.setAnchorPosition(scene.exactA);a.drawRenderer();
    close(a.cameraOrigin(),glm::dvec3(scene.exactCamera()[3]),1e-8,"Restart retained a stale camera anchor.");
    a.release();a.release();
}
void checkIsolationAndFailures()
{
    Scene first,second;Ge::CameraRelativeModelFrame a,b;
    require(a.initialize(&first.engine,&first.modelA,&first.rootA),"First scene initialization failed.");
    require(b.initialize(&second.engine,&second.modelA,&second.rootA),"Second scene initialization failed.");
    a.setAnchorPosition(first.exactA);b.setAnchorPosition(second.exactA+glm::dvec3(.02,.01,.03));
    a.drawRenderer();b.drawRenderer();
    require(glm::length(a.cameraOrigin()-b.cameraOrigin())>.02,"Different engine scenes shared an origin.");
    a.release();require(first.pipelines.lighting==0 && second.pipelines.lighting==b.buffer(),"One scene release cleared another scene.");
    b.release();
    Ge::CameraRelativeModelFrame failure;
    require(!failure.initialize(nullptr,&first.modelA,&first.rootA),"Null engine accepted.");
    first.pipelines.ready=false;
    require(!failure.initialize(&first.engine,&first.modelA,&first.rootA),"Invalid lighting pipeline accepted.");
    first.pipelines.ready=true;RelativeFramesFixture::failCreate=true;
    require(!failure.initialize(&first.engine,&first.modelA,&first.rootA),"Failed buffer allocation was accepted.");
    RelativeFramesFixture::failCreate=false;
    require(first.pipelines.renderers.empty() && first.pipelines.lighting==0 && failure.buffer()==0,"Failed initialization leaked registration.");
    require(failure.initialize(&first.engine,&first.modelA,&first.rootA),"Retry after failure rejected.");
    first.cameras.current=nullptr;failure.drawRenderer();require(failure.stats().uploads==0,"Missing camera published invalid frame.");
    failure.release();
}
}
int main()
{
    try
    {
        checkTwoActors(false);checkTwoActors(true);checkIsolationAndFailures();
        require(RelativeFramesFixture::buffers.empty(),"Test leaked a GPU frame buffer.");
    }
    catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<'\n';return 1;}
    std::cout<<"PASS production relative frames: distinct distant actors, shared precise camera, order independence, nested anchors, ownership and teardown\n";
}
