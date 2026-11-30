// Runs the production worker, solver and deformation with a small imported
// mesh/rig facade and headless GL. No delay hook is injected into production.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <thread>
#include <future>
#include <glm/gtc/matrix_transform.hpp>
#include "SkinnedCloth.hpp"
#include "ShapeBufferSkeleton.hpp"
#include "SkinnedTransform.hpp"
#include "glcore.hpp"
#include "Miscellaneous/ThreadPool.hpp"

// Fail one large buffer growth, allowing CRT/STL bookkeeping and exception
// cleanup to allocate. In MSVC Debug a noexcept vector constructor allocates
// a small iterator proxy; denying that allocation terminates before the worker
// can catch, which would test the CRT rather than our exception boundary.
static std::atomic<bool> failWorkerAllocation{false};
void* operator new(std::size_t size) {
    if (size>=1024 && std::this_thread::get_id()!=ClothTest::mainThread &&
        failWorkerAllocation.exchange(false,std::memory_order_relaxed)) throw std::bad_alloc();
    if (void* result=std::malloc(size ? size : 1)) return result;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr,std::size_t) noexcept { std::free(ptr); }

namespace {
using Clock=std::chrono::steady_clock;
void check(bool condition,const char* message) {
    if(!condition) {std::cerr<<"CHECK FAILED before cleanup: "<<message<<std::endl;throw std::runtime_error(message);}
}
bool finite(const glm::vec3& v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
std::vector<unsigned char> bytes(const Ge::SkinnedCloth& cloth) { return ClothTest::buffers.at(cloth.getBufferID(0)); }
std::vector<unsigned char> geometryBytes(const Ge::SkinnedCloth& cloth) {
    const auto all=bytes(cloth);
    return {all.begin()+sizeof(Ge::ClothRenderHeader),all.end()};
}
Ge::ClothRenderHeader header(const Ge::SkinnedCloth& cloth) {
    Ge::ClothRenderHeader result;const auto all=bytes(cloth);
    std::memcpy(&result,all.data(),sizeof(result));return result;
}
void geometry(const Ge::SkinnedCloth& cloth) {
    check(!cloth.renderVertices().empty(),"empty completed geometry");
    for(const auto& vertex:cloth.renderVertices()) {
        check(finite(glm::vec3(vertex.position))&&finite(glm::vec3(vertex.normal))&&finite(glm::vec3(vertex.tangent)),"torn/nonfinite output snapshot");
        check(finite(glm::vec3(vertex.worldVelocity))&&glm::length(glm::vec3(vertex.worldVelocity))<=300.001f,"invalid/unbounded presentation velocity");
        check(vertex.normal.w>=0&&vertex.normal.w<=1,"attachment presentation mask outside unit interval");
        check(std::abs(glm::length(glm::vec3(vertex.normal))-1)<.002f,"invalid completed normal");
    }
}
bool same(const glm::mat4& a,const glm::mat4& b) {
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)if(std::abs(a[i][j]-b[i][j])>1e-5f)return false;
    return true;
}
template<class Predicate>
void eventually(Ge::SkinnedCloth& cloth, const std::vector<ClothCapsule>& caps,
                Predicate predicate,const char* message,const ClothWind& wind={}) {
    const auto deadline=Clock::now()+std::chrono::seconds(15);
    do {
        check(cloth.update(1.f/120,caps,false,{},wind),"worker failed during update");
        if(predicate())return;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }while(Clock::now()<deadline);
    check(predicate(),message);
}
struct Fixture {
    std::vector<float> pins;
    Ge::ShapeBufferBase shape;
    Ge::ShapeBufferSkeleton buffer;
    Ge::SkinnedTransform first,second;
    std::shared_ptr<const Ge::SkinnedClothMesh> mesh;
    Fixture():shape(vertices(),indices()),buffer(&shape),first(&buffer),second(&buffer) {
        constexpr unsigned side=17;
        pins.resize(side*side,0);
        for(unsigned x=0;x<side;++x) { pins[x]=1; pins[side+x]=.6f; }
        ClothBuildSettings build;build.maxParticles=350;
        mesh=Ge::SkinnedClothMesh::build(&buffer,pins,build);
        check(bool(mesh),"synthetic immutable topology failed");
    }
    static std::vector<Vertex> vertices() {
        constexpr unsigned side=17;std::vector<Vertex> out;
        for(unsigned y=0;y<side;++y)for(unsigned x=0;x<side;++x) {
            Vertex v{};v.pos={float(x)/16-0.5f,1.8f-float(y)*1.8f/16,0};
            v.normal={0,0,1};v.tangents={1,0,0};v.texCoord={float(x)/16,float(y)/16};
            const std::uint32_t packed[3]={0,65535,0};std::memcpy(&v.color,packed,sizeof(packed));out.push_back(v);
        }return out;
    }
    static std::vector<std::uint32_t> indices() {
        constexpr unsigned side=17;std::vector<std::uint32_t> out;
        for(unsigned y=0;y<side-1;++y)for(unsigned x=0;x<side-1;++x) {
            const auto a=y*side+x,b=a+1,c=a+side,d=c+1;
            out.insert(out.end(),{a,c,b,b,c,d});
        }return out;
    }
};
}

int main(int argc, char** argv) {
    std::cout<<std::unitbuf;std::cerr<<std::unitbuf;
    std::cout<<"PHASE fixture construction"<<std::endl;
    try {
        // A two-edge ribbon gives independently calculable world-space strain.
        // Uniform 110m/s travel is safe while it can be predicted, but neither a
        // 33-100ms stale sample nor a finite impulse may produce a long spike.
        {
            const std::vector<glm::vec3> rest{{0,1,0},{0,.9f,0},{0,.8f,0}};
            std::vector<glm::vec3> velocity(3,glm::vec3(110,0,0)),targets=rest,scratch;
            const std::vector<float> pins{1,.5f,0};
            const std::vector<Ge::ClothPresentationEdge> edges{{0,1,.1f},{1,2,.1f}};
            const auto coherent=[&](float age){return Ge::coherentClothPresentation(rest,velocity,targets,pins,edges,age,1,.02f,scratch);};
            for(float age:{1.f/120,1.f/60,1.f/30}) {
                targets=rest;for(auto& point:targets)point.x+=110*age;
                check(coherent(age),"coherent fast translation unnecessarily disabled physical inertia");
            }
            for(float age:{.04f,.06f,.099f,.1f}) {
                targets=rest;for(auto& point:targets)point.x+=110*age;
                check(!coherent(age),"stale fast cloth stretched toward current attachments");
            }
            targets=rest;velocity.assign(3,glm::vec3(0));
            check(coherent(.099f),"stationary delayed cloth was rejected despite unchanged physical edges");
            velocity[2]=glm::vec3(10000,0,0);
            check(!coherent(1.f/60),"finite contact impulse escaped presentation strain guard");
            velocity.assign(3,glm::vec3(0));
            targets[0].x=3;
            check(!coherent(0),"fresh but displaced current attachment stretched cloth");
            // A finely subdivided 0.5m rope can pass every edge allowance while
            // extending 2m overall. Its material path to the hard pin forbids it.
            std::vector<glm::vec3> rope(101),ropeVelocity(101,glm::vec3(0)),ropeTargets(101,glm::vec3(0));
            std::vector<float> ropePins(101,0);ropePins[0]=1;
            std::vector<Ge::ClothPresentationEdge> ropeEdges,ropeTethers;
            for(unsigned i=1;i<rope.size();++i) {
                rope[i]=glm::vec3(.02f*i,0,0);
                ropeEdges.push_back({i-1,i,.005f});ropeTethers.push_back({i,0,.005f*i});
            }
            check(Ge::coherentClothPresentation(rope,ropeVelocity,ropeTargets,ropePins,ropeEdges,0,1,.02f,scratch),
                "fine-rope fixture should isolate accumulated rather than local edge strain");
            check(!Ge::coherentClothPresentation(rope,ropeVelocity,ropeTargets,ropePins,ropeEdges,0,1,.02f,scratch,ropeTethers),
                "accumulated rope extension escaped material-length attachment bounds");
            check(!Ge::coherentClothPresentation(rope,ropeVelocity,ropeTargets,ropePins,ropeEdges,0,1,
                Ge::clothPresentationMargin(1.14f,.135f),scratch,ropeTethers),
                "body contact clearance accumulated into a multi-metre ribbon");
            // Invalid data must still fall back when the render caller enables
            // fast math. Test inputs and arithmetic overflow independently.
            targets=rest;velocity.assign(3,glm::vec3(0));
            for(float invalid:{std::numeric_limits<float>::quiet_NaN(),
                std::numeric_limits<float>::infinity(),-std::numeric_limits<float>::infinity()}) {
                targets[0].x=invalid;
                check(!coherent(0),"nonfinite skin target escaped presentation validation");
                targets=rest;velocity[2].x=invalid;
                check(!coherent(0),"nonfinite physical velocity escaped presentation validation");
                velocity.assign(3,glm::vec3(0));
                check(!coherent(invalid),"nonfinite prediction age escaped presentation validation");
                auto badPins=pins;badPins[1]=invalid;
                check(!Ge::coherentClothPresentation(rest,velocity,targets,badPins,edges,0,1,.02f,scratch),
                    "nonfinite attachment weight escaped presentation validation");
                auto badPositions=rest;badPositions[2].z=invalid;
                check(!Ge::coherentClothPresentation(badPositions,velocity,targets,pins,edges,0,1,.02f,scratch),
                    "nonfinite proxy position escaped presentation validation");
                auto badEdges=edges;badEdges[0].restLength=invalid;
                check(!Ge::coherentClothPresentation(rest,velocity,targets,pins,badEdges,0,1,.02f,scratch),
                    "nonfinite material bound escaped presentation validation");
            }
            velocity[2].x=std::numeric_limits<float>::max();
            check(!coherent(1.f/60),"squared speed overflow escaped presentation validation");
            auto transported=rest;for(auto& point:transported)point.z+=110.f/60;
            Ge::clothPresentationVelocities(transported,rest,1.f/60,velocity);
            for(const auto& value:velocity)check(std::abs(value.z-110)<.001f,
                "presentation lost transport suppressed by separation-only kinetic contacts");
            Ge::clothPresentationVelocities(transported,{},1.f/60,velocity);
            for(const auto& value:velocity)check(glm::dot(value,value)==0,
                "reset presentation extrapolated across an unrelated old generation");
            Ge::clothPresentationVelocities(transported,rest,0,velocity);
            for(const auto& value:velocity)check(glm::dot(value,value)==0,"zero-time presentation injected velocity");
            transported[2].z=10000;
            Ge::clothPresentationVelocities(transported,rest,1.f/60,velocity);
            check(std::abs(glm::length(velocity[2])-300)<.001f,"observed presentation velocity escaped its bound");
            std::cout<<"PASS proxy presentation rejects delayed/impulsive ribbons while preserving coherent 110m/s travel\n";
        }
        if(argc>1 && std::strcmp(argv[1],"--presentation-only")==0) return EXIT_SUCCESS;
        ThreadPool pool(2);
        ThreadPool* sharedPool = argc > 1 ? &pool : nullptr;
        Fixture fixture;std::cout<<"PHASE fixture ready; bind two cloth instances"<<std::endl;Ge::SkinnedCloth first,second;ClothSettings settings;
        settings.iterations=16;settings.maxSubsteps=1;
        {
            Ge::SkinnedTransform stationary(&fixture.buffer), carried(&fixture.buffer);
            Ge::SkinnedCloth localA, localB;
            check(localA.bind(fixture.mesh,&stationary,settings)&&localB.bind(fixture.mesh,&carried,settings),
                "local accessory fixtures failed to bind");
            localA.setActorLocalSimulation(true);localB.setActorLocalSimulation(true);
            localA.setAutomaticTeleportReset(false);localB.setAutomaticTeleportReset(false);
            const std::vector<ClothCapsule> localCaps{{{0,.9f,-.17f},{0,1.4f,-.17f},.12f,.3f}};
            const std::vector<ClothPlane> localPlanes{{{0,1,0},-.02f,.2f}};
            ClothWind air;air.velocity={1,0,5};air.drag=.3f;
            check(localA.update(0,localCaps,false,localPlanes,air)&&localB.update(0,localCaps,false,localPlanes,air),
                "local accessory initialization failed");
            const auto epoch=localB.currentEpoch();
            for(unsigned frame=1;frame<=120;++frame) {
                const glm::mat4 rotation=glm::rotate(glm::mat4(1),.04f*frame,glm::vec3(0,1,0));
                carried.world=glm::translate(glm::mat4(1),glm::vec3(100+frame*2,0,-60))*rotation;
                auto movingCaps=localCaps;
                for(auto& cap:movingCaps) {
                    cap.a=glm::vec3(carried.world*glm::vec4(cap.a,1));
                    cap.b=glm::vec3(carried.world*glm::vec4(cap.b,1));
                }
                ClothWind movingAir=air;movingAir.velocity=glm::mat3(rotation)*air.velocity;
                check(localA.update(1.f/120,localCaps,false,localPlanes,air)&&
                    localB.update(1.f/120,movingCaps,false,localPlanes,movingAir),"local accessory step failed");
                check(localB.currentEpoch()==epoch,"fast local accessory motion triggered an implicit reset");
                check(localA.outputReady()&&localB.outputReady(),"actor-local motion suppressed accessory physics");
                const auto& a=localA.renderVertices();const auto& b=localB.renderVertices();
                for(std::size_t i=0;i<a.size();++i)
                    check(glm::length(glm::vec3(a[i].position-b[i].position))<.002f,
                        "rigid travel/rotation altered local accessory dynamics");
                check(header(localB).presentation.z==1&&same(header(localB).sourceWorld,carried.world),
                    "local accessory presentation did not follow current actor frame");
            }
            std::cout<<"PASS actor-local accessory wind/capsules/planes remain invariant during fast translation and rotation\n";
        }
        {
            // The producer can bypass float world coordinates entirely for
            // body-attached contacts. Legacy world inputs remain the default.
            Ge::SkinnedTransform stationary(&fixture.buffer), carried(&fixture.buffer);
            stationary.world=glm::scale(glm::mat4(1),glm::vec3(1.25f));
            carried.world=stationary.world;
            Ge::SkinnedCloth legacy, local;
            check(legacy.bind(fixture.mesh,&stationary,settings)&&local.bind(fixture.mesh,&carried,settings),
                "direct local contact fixtures failed to bind");
            legacy.setActorLocalSimulation(true);local.setActorLocalSimulation(true);
            legacy.setAutomaticTeleportReset(false);local.setAutomaticTeleportReset(false);
            local.setActorLocalColliders(true);
            const std::vector<ClothCapsule> caps{{{0,.9f,-.17f},{0,1.4f,-.17f},.12f,.3f}};
            const std::vector<ClothPlane> planes{{{0,1,0},-.02f,.2f}};
            ClothWind air;air.velocity={1,0,5};air.drag=.3f;
            check(legacy.update(0,caps,false,planes,air)&&local.update(0,caps,false,planes,air),
                "direct local contact initialization failed");
            const auto epoch=local.currentEpoch();
            for(unsigned frame=1;frame<=120;++frame) {
                const glm::mat4 rotation=glm::rotate(glm::mat4(1),.04f*frame,glm::vec3(0,1,0));
                carried.world=glm::translate(glm::mat4(1),
                    glm::vec3(100000000.0f+frame*2,-200000000.0f,300000000.0f))*rotation*stationary.world;
                ClothWind movingAir=air;movingAir.velocity=glm::mat3(rotation)*air.velocity;
                check(legacy.update(1.f/120,caps,false,planes,air)&&
                    local.update(1.f/120,caps,false,planes,movingAir),"direct local contact step failed");
                check(local.currentEpoch()==epoch,"direct local contacts triggered an implicit reset");
                check(local.outputReady(),"direct local contacts suppressed accessory physics");
                const auto& a=legacy.renderVertices();const auto& b=local.renderVertices();
                for(std::size_t i=0;i<a.size();++i)
                    check(glm::length(glm::vec3(a[i].position-b[i].position))<.002f,
                        "large world origin changed direct local accessory contacts");
                geometry(local);
            }
            // Switching conventions invalidates old results, while an
            // idempotent setter does not restart the worker/solver generation.
            local.setActorLocalColliders(true);
            check(local.update(1.f/120,caps,false,planes,air)&&local.currentEpoch()==epoch,
                "idempotent collider convention reset accessory physics");
            carried.world=stationary.world;
            local.setActorLocalColliders(false);
            check(local.update(1.f/120,caps,false,planes,air)&&local.currentEpoch()>epoch,
                "collider convention change failed to reset simulation");
            std::cout<<"PASS direct actor-local contacts preserve legacy near-origin dynamics at 100000km on all axes\n";
        }
        check(first.bind(fixture.mesh,&fixture.first,settings)&&second.bind(fixture.mesh,&fixture.second,settings),"bind failed");
        check(first.getBufferID(0)!=second.getBufferID(0),"instances share SSBO");geometry(first);
        std::cout<<"PHASE bound; start two workers"<<std::endl;
        check(first.startAsync(sharedPool)&&second.startAsync(sharedPool),"asynchronous workers failed to start");
        check(first.asyncEnabled()&&first.simulation()==nullptr,"running worker exposes live mutable solver");
        check(first.startAsync(sharedPool),"starting existing worker should be idempotent");
        std::vector<ClothCapsule> heavyCaps(24,{{0,.9f,-.17f},{0,1.4f,-.17f},.12f,.3f});
        std::cout<<"PHASE workers started; wait first result"<<std::endl;
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().workerSeconds>0;},"first asynchronous result missing");
        std::cout<<"PHASE first result ready; wait second result"<<std::endl;
        eventually(second,{},[&]{return second.asyncDiagnostics().workerSeconds>0;},"second asynchronous result missing");
        geometry(first);geometry(second);
        std::cout<<"PASS persistent production worker/shared immutable mesh/independent SSBO/main-owned geometry\n";

        ClothWind visibleWind;visibleWind.velocity={0,0,8};visibleWind.drag=1.0f;
        const float initialHem=second.renderVertices().back().position.z;
        eventually(second,{},[&]{return second.renderVertices().back().position.z>initialHem+.05f;},
            "wind snapshot did not move the asynchronous free hem",visibleWind);
        if(sharedPool) {
            std::atomic<bool> otherJob{false};
            sharedPool->enqueue(std::function<void()>([&]{otherJob.store(true,std::memory_order_release);}));
            eventually(first,heavyCaps,[&]{return otherJob.load(std::memory_order_acquire);},
                "cloth occupied shared workers and starved another CPU task");
        }
        std::cout<<"PASS aerodynamic wind reaches completed geometry; shared workers release capacity\n";

        std::cout<<"PHASE overload producer"<<std::endl;
        const double beginning=first.asyncDiagnostics().gameSeconds;
        auto prior=geometryBytes(first);unsigned retained=0;const auto initialEpoch=first.currentEpoch();
        for(unsigned i=0;i<250;++i) {
            fixture.first.pose[0]=glm::translate(glm::mat4(1),glm::vec3(float(i)*.00001f,0,0));
            check(first.update(.001f,heavyCaps),"input publication failed");
            auto current=geometryBytes(first);retained+=current==prior;prior=std::move(current);
        }
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().gameSeconds>=beginning+.245;},"coalescing lost cumulative game time");
        check(first.currentEpoch()==initialEpoch,"ordinary pose changes reset worker");
        check(retained>125,"render submitted work synchronously instead of retaining completed snapshot");
        check(first.asyncDiagnostics().epoch==first.currentEpoch(),"consumed stale generation");
        check(first.asyncDiagnostics().substeps<=1,"worker exceeded bounded catch-up budget");geometry(first);
        std::cout<<"PASS overloaded render submissions keep coherent old result/coalesced clock/bounded substeps\n";

        std::cout<<"PHASE pause freeze"<<std::endl;
        check(first.update(0,heavyCaps),"pause failed");const auto paused=bytes(first);const auto uploadCount=ClothTest::uploads;
        for(unsigned i=0;i<20;++i) {std::this_thread::sleep_for(std::chrono::milliseconds(2));check(first.update(0,heavyCaps),"paused update failed");check(bytes(first)==paused,"in-flight result changed paused visible mesh");}
        check(ClothTest::uploads==uploadCount,"pause redundantly uploads SSBO");
        const auto cadenceEpoch=first.currentEpoch();
        first.setFixedSeconds(1.f/240);
        first.setFixedSeconds(0);first.setFixedSeconds(-1);first.setFixedSeconds(std::nanf(""));
        first.setFixedSeconds(std::numeric_limits<float>::infinity());
        for(unsigned i=0;i<20;++i) {
            check(first.update(0,heavyCaps),"paused cadence update failed");
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            check(bytes(first)==paused&&ClothTest::uploads==uploadCount,"cadence change modifies a paused snapshot");
            check(first.currentEpoch()==cadenceEpoch,"cadence change resets the worker generation");
        }
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().fixedSeconds==1.f/240;},"new fixed frequency did not reach the persistent worker");
        check(second.asyncDiagnostics().fixedSeconds==1.f/120,"one actor changed another actor's fixed frequency");
        check(first.currentEpoch()==cadenceEpoch,"resuming a new cadence resets physical state");
        geometry(first);
        first.setFixedSeconds(1.f);
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().fixedSeconds==1.f/30;},"worker cadence lower bound was not applied");
        first.setFixedSeconds(.000001f);
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().fixedSeconds==1.f/480;},"worker cadence upper bound was not applied");
        check(first.currentEpoch()==cadenceEpoch,"bounded cadence change resets physical state");
        first.setFixedSeconds(1.f/120);
        eventually(first,heavyCaps,[&]{return first.asyncDiagnostics().fixedSeconds==1.f/120;},"original worker cadence was not restored");
        std::cout<<"PASS game-time pause/cadence changes freeze snapshot; persistent worker updates frequency without reset\n";

        std::cout<<"PHASE discontinuity resets"<<std::endl;
        for(unsigned change=0;change<4;++change) {
            std::cout<<"PHASE reset "<<change<<std::endl;
            const auto epoch=first.currentEpoch();
            if(change==0)fixture.first.world=glm::translate(glm::mat4(1),glm::vec3(30,0,0));
            if(change==1)fixture.first.world=glm::scale(fixture.first.world,glm::vec3(3));
            if(change==2)fixture.first.world=glm::rotate(fixture.first.world,glm::radians(180.f),glm::vec3(0,1,0));
            if(change==3)fixture.first.world=glm::scale(fixture.first.world,glm::vec3(-1,1,1));
            check(first.update(1.f/120,{}),"reset submission failed");check(first.currentEpoch()>epoch,"discontinuity did not invalidate generation");
            eventually(first,{},[&]{return first.outputReady()&&first.asyncDiagnostics().epoch==first.currentEpoch();},"reset generation was dropped");
            check(same(first.snapshotWorld(),fixture.first.world),"old transform accepted after reset");geometry(first);
        }
        const auto gradualEpoch=first.currentEpoch();
        for(unsigned i=0;i<6;++i) {fixture.first.world=glm::scale(fixture.first.world,glm::vec3(1.0005f));check(first.update(1.f/120,{}),"gradual scale input failed");}
        check(first.currentEpoch()>gradualEpoch,"small uniform scale drift never reset material lengths");
        eventually(first,{},[&]{return first.outputReady()&&first.asyncDiagnostics().epoch==first.currentEpoch();},"gradual scale generation missing");
        std::cout<<"PASS teleport/3x/rotation/reflection and cumulative tiny scaling reject old generations\n";

        std::cout<<"PHASE explicit teleport policy and wind snapshot"<<std::endl;
        first.setAutomaticTeleportReset(false);
        const auto fastEpoch=first.currentEpoch();
        fixture.first.world=glm::translate(fixture.first.world,glm::vec3(20,0,0));
        ClothWind gust;gust.velocity={0,0,12};gust.drag=1.0f;
        check(first.update(1.f/60,{},false,{},gust),"fast movement/wind submission failed");
        check(first.currentEpoch()==fastEpoch,"known ordinary high-speed movement reset the cloth");
        eventually(first,{},[&]{return first.outputReady()&&same(first.snapshotWorld(),fixture.first.world);},"high-speed pooled snapshot missing");
        check(first.asyncDiagnostics().epoch==fastEpoch,"worker heuristics reset explicit-teleport actor");geometry(first);
        first.reset();
        eventually(first,{},[&]{return first.outputReady()&&first.currentEpoch()>fastEpoch;},"explicit high-speed actor teleport reset missing");
        first.setAutomaticTeleportReset(true);
        std::cout<<"PASS fast actor keeps simulation generation; explicit teleport still resets\n";

        std::cout<<"PHASE hide/reappear"<<std::endl;
        first.setActive(false);const auto hidden=bytes(first);const auto hiddenUploads=ClothTest::uploads;
        for(unsigned i=0;i<25;++i){check(first.update(1.f/60,heavyCaps),"hidden update failed");std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        check(bytes(first)==hidden&&ClothTest::uploads==hiddenUploads,"inactive cloth consumes or uploads work");
        first.setActive(true);check(!first.outputReady(),"reappearance displays pre-hide geometry");
        first.reset();check(first.update(1.f/120,{}),"explicit reset failed");const auto resetEpoch=first.currentEpoch();
        for(unsigned i=0;i<20;++i)check(first.update(1.f/120,{}),"coalesced reset publication failed");
        eventually(first,{},[&]{return first.outputReady()&&first.asyncDiagnostics().epoch==resetEpoch;},"coalescing erased reset");
        std::cout<<"PASS hidden worker is suspended/reappearance invalidates/explicit reset survives overwritten requests\n";

        std::cout<<"PHASE invalid capture recovery"<<std::endl;
        const auto validWorld=fixture.first.world;fixture.first.world[0][0]=std::nanf("");
        check(!first.update(1.f/120,{}),"invalid capture accepted");check(!first.outputReady(),"invalid capture leaves obsolete output drawable");
        fixture.first.world=validWorld;
        eventually(first,{},[&]{return first.outputReady();},"valid input did not recover from rejected capture");
        std::cout<<"PASS invalid transform is rejected before publication and valid input recovers\n";

        std::cout<<"PHASE in-flight instance shutdown"<<std::endl;
        const auto firstBuffer=first.getBufferID(0),secondBuffer=second.getBufferID(0);
        check(first.update(1.f/120,heavyCaps),"shutdown job failed");std::cout<<"PHASE join first worker"<<std::endl;first.release();std::cout<<"PHASE first joined"<<std::endl;
        check(!ClothTest::buffers.count(firstBuffer)&&ClothTest::buffers.count(secondBuffer),"joining one instance damages other buffers");
        eventually(second,{},[&]{return second.outputReady();},"other instance failed after release");geometry(second);std::cout<<"PHASE join second worker"<<std::endl;second.release();std::cout<<"PHASE second joined"<<std::endl;
        check(ClothTest::buffers.empty(),"SSBO leak after worker joins");
        std::cout<<"PASS in-flight shutdown joins before mesh/GL release and other instance survives\n";

        std::cout<<"PHASE deliberately stalled shared worker and current root"<<std::endl;
        for(bool actorLocal : {false, true})
        {
            ThreadPool blockedPool(1);
            std::promise<void> unblock,entered;
            const auto gate=unblock.get_future().share();
            blockedPool.enqueue(std::function<void()>([gate,&entered]{entered.set_value();gate.wait();}));
            entered.get_future().wait();
            Ge::SkinnedTransform moving(&fixture.buffer);
            Ge::SkinnedCloth delayed;
            struct ReleaseGate {
                std::promise<void>& gate;
                ~ReleaseGate(){try{gate.set_value();}catch(const std::future_error&) {}}
            } releaseGate{unblock};
            check(delayed.bind(fixture.mesh,&moving,settings),"delayed fixture bind failed");
            delayed.setAutomaticTeleportReset(false);
            delayed.setActorLocalSimulation(actorLocal);
            check(delayed.update(0,{}),"delayed local policy initialization failed");
            check(delayed.startAsync(&blockedPool),"delayed pooled worker failed");
            const auto sampledWorld=header(delayed).sourceWorld;
            const auto sampledGeometry=geometryBytes(delayed);
            moving.world=glm::translate(glm::mat4(1),glm::vec3(actorLocal ? 8.0f : .02f,0,0));
            if(actorLocal) moving.world=glm::rotate(moving.world,.8f,glm::vec3(0,1,0));
            moving.pose[0]=glm::translate(glm::mat4(1),glm::vec3(0,.002f,0));
            // A single 0.10f frame must not count as older than the 100ms
            // presentation limit merely because its clock uses doubles.
            if(actorLocal) check(delayed.update(.10f,{}),"low-FPS local actor update failed");
            else for(unsigned i=0;i<5;++i)check(delayed.update(1.f/60,{}),"moving actor blocked on delayed simulation");
            const auto aged=header(delayed);
            if(actorLocal) {
                check(same(aged.sourceWorld,moving.world)&&aged.presentation.z==1,
                    "delayed local accessory failed to follow current actor frame");
                check(delayed.outputReady(),"rapid actor travel suppressed valid local accessory physics");
            } else check(same(aged.sourceWorld,sampledWorld)&&!same(aged.sourceWorld,moving.world),
                "free world-space cloth inherited the new root before its CPU simulation ran");
            check(geometryBytes(delayed)==sampledGeometry,"presentation time rewrote delayed physical geometry");
            check(aged.presentation.x>0&&aged.presentation.x<=1.f/30+.00001f,"snapshot prediction age is unbounded");
            for(unsigned i=0;i<3;++i)check(delayed.update(1.f/60,{}),"stalled actor update failed");
            check(!delayed.outputReady(),"arbitrarily stale cloth remained drawable instead of skinned fallback");
            unblock.set_value();
            eventually(delayed,{},[&]{return delayed.outputReady()&&same(delayed.snapshotWorld(),moving.world);},
                "new completed snapshot did not recover from stale fallback");
            delayed.reset();
            check(!delayed.outputReady(),"explicit teleport left stale world-space cloth drawable");
        }
        check(ClothTest::buffers.empty(),"delayed presentation fixture leaked buffers");
        std::cout<<"PASS delayed CPU sample retains world frame, bounded prediction, long-lag fallback and recovery\n";

        std::cout<<"PHASE worker allocation failure fixture"<<std::endl;
        Ge::SkinnedCloth failing;check(failing.bind(fixture.mesh,&fixture.second,settings)&&failing.startAsync(sharedPool),"failure fixture did not start");
        std::cout<<"PHASE deny one large worker allocation; publish failure job"<<std::endl;
        failWorkerAllocation.store(true,std::memory_order_relaxed);check(failing.update(1.f/120,heavyCaps),"failure request was not published");
        const auto deadline=Clock::now()+std::chrono::seconds(15);
        while(!failing.workerFailed()&&Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(2));
        failWorkerAllocation.store(false,std::memory_order_relaxed);
        std::cout<<"PHASE allocation failure reported="<<failing.workerFailed()<<"; joining"<<std::endl;
        check(failing.workerFailed(),"worker allocation exception escaped or was not reported");check(!failing.update(1.f/120,{}),"failed worker update silently succeeds");failing.release();std::cout<<"PHASE failed worker joined"<<std::endl;
        check(ClothTest::buffers.empty()&&ClothTest::foreignCalls.load()==0,"worker touched scene/GL or leaked buffers");
        std::cout<<"PASS worker allocation exception is contained/reported; no scene/GL access outside main thread\n";
    }catch(const std::exception& error) {failWorkerAllocation.store(false);std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
}
