#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "glcore.hpp"
#include "MeteorShowerEffects.hpp"
#include "EnduranceCameraEffects.hpp"
#include "CameraRelativeModelFrame.hpp"
#include "PointeurClass.hpp"
#include "GraphiquePipeline.hpp"
#include "RenderingEngine.hpp"
#include "FrameBuffer.hpp"
#include "Atmosphere.hpp"
#include "GraphicsDataMisc.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace
{
constexpr char ShaderRoot[]="../ENDURANCE/Ressources/Shader/Meteorite/";
constexpr unsigned FlameSegments=24, FlameStrands=4;
bool finite(float v) { std::uint32_t bits;std::memcpy(&bits,&v,sizeof bits);return (bits&0x7f800000u)!=0x7f800000u; }
bool finite(double v) { std::uint64_t bits;std::memcpy(&bits,&v,sizeof bits);return (bits&0x7ff0000000000000ull)!=0x7ff0000000000000ull; }
bool finite(glm::dvec3 v) {return finite(v.x)&&finite(v.y)&&finite(v.z);}
bool finite(glm::vec3 v) {return finite(v.x)&&finite(v.y)&&finite(v.z);}
float bound(float v,float lo,float hi,float fallback) {return finite(v)?std::clamp(v,lo,hi):fallback;}
glm::vec3 unit(glm::vec3 v,glm::vec3 fallback) {return finite(v)&&glm::dot(v,v)>1.e-8f?glm::normalize(v):fallback;}
glm::vec3 limit(glm::vec3 v,float maxLength)
{
 if(!finite(v)) return {};
 const float large=(std::max)({std::abs(v.x),std::abs(v.y),std::abs(v.z)});
 if(large>maxLength) v*=maxLength/large;
 const float length=glm::length(v);return length>maxLength?v*(maxLength/length):v;
}
std::uint32_t hash(std::uint32_t v) {v^=v>>16;v*=0x7feb352du;v^=v>>15;v*=0x846ca68bu;return v^(v>>16);}
    struct Binding
    {
        GLint buffer = 0;
        GLint64 start = 0, size = 0;
        void capture(GLenum target, GLenum startName, GLenum sizeName, unsigned index)
        {
            glGetIntegeri_v(target, index, &buffer);
            glGetInteger64i_v(startName, index, &start);
            glGetInteger64i_v(sizeName, index, &size);
        }
        void restore(GLenum target, unsigned index) const
        {
            if (buffer && size > 0)
                glBindBufferRange(target, index, static_cast<GLuint>(buffer),
                    static_cast<GLintptr>(start), static_cast<GLsizeiptr>(size));
            else glBindBufferBase(target, index, static_cast<GLuint>(buffer));
        }
    };
    struct RenderState
    {
        GLint program = 0, vao = 0, activeTexture = 0, storage = 0, uniform = 0;
        GLint srcRGB = 0, dstRGB = 0, srcAlpha = 0, dstAlpha = 0, eqRGB = 0, eqAlpha = 0;
        GLboolean cull = GL_FALSE, blend = GL_FALSE, depth = GL_FALSE;
        Binding records, medium;
        const std::array<unsigned, 3> units{{0, 12, 13}};
        const std::array<GLenum, 3> targets{{GL_TEXTURE_2D, GL_TEXTURE_3D, GL_TEXTURE_3D}};
        std::array<GLint, 3> textures{}, samplers{};
        RenderState()
        {
            glGetIntegerv(GL_CURRENT_PROGRAM, &program);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
            glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &storage);
            glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &uniform);
            records.capture(GL_SHADER_STORAGE_BUFFER_BINDING, GL_SHADER_STORAGE_BUFFER_START, GL_SHADER_STORAGE_BUFFER_SIZE, 6);
            medium.capture(GL_UNIFORM_BUFFER_BINDING, GL_UNIFORM_BUFFER_START, GL_UNIFORM_BUFFER_SIZE, 6);
            glGetIntegerv(GL_BLEND_SRC_RGB, &srcRGB); glGetIntegerv(GL_BLEND_DST_RGB, &dstRGB);
            glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha); glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
            glGetIntegerv(GL_BLEND_EQUATION_RGB, &eqRGB); glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqAlpha);
            cull = glIsEnabled(GL_CULL_FACE); blend = glIsEnabled(GL_BLEND); depth = glIsEnabled(GL_DEPTH_TEST);
            for (unsigned i = 0; i < units.size(); ++i)
            {
                glActiveTexture(GL_TEXTURE0+units[i]);
                glGetIntegerv(i == 0 ? GL_TEXTURE_BINDING_2D : GL_TEXTURE_BINDING_3D, &textures[i]);
                glGetIntegeri_v(GL_SAMPLER_BINDING, units[i], &samplers[i]);
            }
        }
        ~RenderState()
        {
            for (unsigned i = 0; i < units.size(); ++i)
            {
                glActiveTexture(GL_TEXTURE0+units[i]);
                glBindTexture(targets[i], static_cast<GLuint>(textures[i]));
                glBindSampler(units[i], static_cast<GLuint>(samplers[i]));
            }
            glActiveTexture(static_cast<GLenum>(activeTexture));
            records.restore(GL_SHADER_STORAGE_BUFFER, 6); medium.restore(GL_UNIFORM_BUFFER, 6);
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, static_cast<GLuint>(storage));
            glBindBuffer(GL_UNIFORM_BUFFER, static_cast<GLuint>(uniform));
            glBlendFuncSeparate(srcRGB, dstRGB, srcAlpha, dstAlpha);
            glBlendEquationSeparate(eqRGB, eqAlpha);
            if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
            if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
            if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
            glBindVertexArray(static_cast<GLuint>(vao)); glUseProgram(static_cast<GLuint>(program));
            // Depth writes intentionally follow the renderer's bool* protocol.
        }
    };

struct GpuRecord
{
 glm::vec4 positionAge{0};
 glm::vec4 directionLife{0,1,0,1};
 glm::vec4 windDiameter{0};
 glm::vec4 velocityStrength{0};
 glm::uvec4 seedKind{0};
};
static_assert(sizeof(GpuRecord)==80,"Meteor effect std430 record");
}

namespace EnduranceMeteor
{
struct MeteorShowerEffects::Impl
{
 struct Cloud
 {
  glm::dvec3 position{0},birthWind{0};
  glm::vec3 direction{0,1,0},velocity{0};
  float age=-1,life=1,diameter=20,strength=1;
  std::uint32_t seed=1;
 };
 struct Head {FlightEmitter value;glm::dvec3 previous{0};float interval=0;bool seen=false;};
 const ptrClass* engine=nullptr;
 const Ge::CameraRelativeModelFrame* frame=nullptr;
 Ge::GraphiquePipeline *particles=nullptr,*flames=nullptr;
 GLuint vao=0,buffer=0;
 struct Locations {GLint origin=-1,resolution=-1,atmosphere=-1,pass=-1,offset=-1,time=-1;} particleLoc,flameLoc;
 std::array<Head,MaxFlights> heads{};
 std::array<Cloud,MaxSmokeKnots> smoke{};
 std::array<Cloud,MaxImpacts> blasts{};
 std::array<std::uint64_t,MaxImpacts*4> impactIds{};
 unsigned nextImpactId=0, nextSmokeSlot=0;
 std::array<GpuRecord,MaxFlights+MaxSmokeKnots+MaxImpacts> upload{};
 std::array<std::pair<double,unsigned>,MaxSmokeKnots+MaxImpacts> order{};
 glm::dvec3 windDisplacement{0},listener{0};
 double seconds=0;
 Stats stats;
 std::string error;

 void registration(bool on)
 {
  if(stats.registered==on || !engine || !engine->renderingEngine)return;
  if(on)engine->renderingEngine->addTransparencyCallback(this,[this](bool* write){render(write);});
  else engine->renderingEngine->removeTransparencyCallback(this);
  stats.registered=on;
 }
 void recount()
 {
  stats.flights=stats.smokeKnots=stats.impacts=0;
  for(const auto& head:heads) if(head.seen)++stats.flights;
  for(const auto& cloud:smoke) if(cloud.age>=0)++stats.smokeKnots;
  for(const auto& cloud:blasts) if(cloud.age>=0)++stats.impacts;
  registration(stats.flights||stats.smokeKnots||stats.impacts);
 }
 void clear()
 {
  registration(false);heads={};smoke={};blasts={};impactIds={};nextImpactId=0;nextSmokeSlot=0;
  windDisplacement=glm::dvec3(0);seconds=0;stats.flights=stats.smokeKnots=stats.impacts=0;
 }
 void release()
 {
  clear();
  if(buffer)glDeleteBuffers(1,&buffer);
  if(vao)glDeleteVertexArrays(1,&vao);
  if(engine&&engine->graphiquePipelineManager)
  {
   if(particles)engine->graphiquePipelineManager->destroyPipeline(particles);
   if(flames)engine->graphiquePipelineManager->destroyPipeline(flames);
  }
  particles=flames=nullptr;buffer=vao=0;engine=nullptr;frame=nullptr;stats={};
 }
 void newSmoke(const FlightEmitter& head,const glm::dvec3& position)
 {
  // Far trails retain a readable flame without filling kilometres of sky
  // with translucent quads. This bounds both CPU admission and overdraw.
  const double distance=glm::length(position-listener);
  if(distance>18000.0 || double(head.diameter)/std::max(distance,1.0)<.0008)return;
  // Keep the full authored lifetime even under pressure. The expanded fixed
  // pool drops new knots rather than visibly removing an existing smoke trail.
  if(stats.smokeKnots>=MaxSmokeKnots){++stats.dropped;return;}
  while(smoke[nextSmokeSlot].age>=0)nextSmokeSlot=(nextSmokeSlot+1)%MaxSmokeKnots;
  auto* slot=&smoke[nextSmokeSlot];nextSmokeSlot=(nextSmokeSlot+1)%MaxSmokeKnots;
  ++stats.smokeKnots;
  const float d=head.diameter;
  slot->position=position-glm::dvec3(unit(head.velocity,{0,-1,0}))*double(d*.2f);
  slot->birthWind=windDisplacement;slot->direction=-unit(head.velocity,{0,-1,0});
  slot->velocity=-head.velocity*.055f;
  slot->age=0;slot->life=3.0f*std::clamp(3.0f+d*.012f,3.0f,9.0f);
  slot->diameter=d;slot->strength=head.strength;
  slot->seed=hash(std::uint32_t(head.id)^std::uint32_t(++stats.emittedSmoke));
 }
 GpuRecord record(const Cloud& cloud,const glm::dvec3& origin,unsigned kind) const
 {
  GpuRecord gpu;
  gpu.positionAge=glm::vec4(glm::vec3(cloud.position-origin),cloud.age);
  gpu.directionLife=glm::vec4(cloud.direction,cloud.life);
  gpu.windDiameter=glm::vec4(glm::vec3(windDisplacement-cloud.birthWind),cloud.diameter);
  gpu.velocityStrength=glm::vec4(cloud.velocity,cloud.strength);
  gpu.seedKind=glm::uvec4(cloud.seed,kind,0,0);
  return gpu;
 }
 void setup(Ge::GraphiquePipeline* pipeline,const Locations& locations,const glm::dvec3& origin)
 {
  const GLuint program=pipeline->getProgram();
  if(auto* atmosphere=engine->renderingEngine->getAtmosphere())atmosphere->bindParticleMedium(program,locations.atmosphere);
  else glProgramUniform1i(program,locations.atmosphere,0);
  const auto floatOrigin=glm::vec3(origin);
  glProgramUniform3fv(program,locations.origin,1,&floatOrigin.x);
  glProgramUniform2f(program,locations.resolution,1.f/float(std::max(engine->gdm->str_width,1u)),1.f/float(std::max(engine->gdm->str_height,1u)));
  glProgramUniform1f(program,locations.time,float(std::fmod(seconds,1024.0)));
  glUseProgram(program);
 }
 void render(bool* depthWrite)
 {
  if(!stats.registered||!particles||!flames||!engine||!engine->renderingEngine->getFrameBuffer())return;
  const RenderState state;
  const glm::dvec3 origin=frame?frame->cameraOrigin():listener;
  unsigned headCount=0,cloudCount=0,impactCount=0;
  // Camera subtraction happens in double immediately before upload. Nothing
  // on the GPU receives a distant absolute position for local geometry.
  for(const auto& head:heads) if(head.seen)
  {
   const auto& value=head.value;
   if(glm::length(value.position-origin)>22000.0)continue;
   auto& gpu=upload[headCount++];
   gpu.positionAge=glm::vec4(glm::vec3(value.position-origin),0);
   gpu.directionLife=glm::vec4(unit(value.velocity,{0,-1,0}),glm::length(value.velocity));
   gpu.windDiameter=glm::vec4(0,0,0,value.diameter);
   gpu.velocityStrength=glm::vec4(value.velocity,value.strength);
   gpu.seedKind=glm::uvec4(hash(std::uint32_t(value.id)),0,0,0);
  }
  for(unsigned i=0;i<smoke.size();++i) if(smoke[i].age>=0)
   order[cloudCount++]={glm::dot(smoke[i].position-origin,smoke[i].position-origin),i};
  std::sort(order.begin(),order.begin()+cloudCount,[](auto a,auto b){return a.first>b.first;});
  for(unsigned i=0;i<cloudCount;++i) upload[headCount+i]=record(smoke[order[i].second],origin,0);
  for(unsigned i=0;i<blasts.size();++i) if(blasts[i].age>=0)
   order[impactCount++]={glm::dot(blasts[i].position-origin,blasts[i].position-origin),i};
  std::sort(order.begin(),order.begin()+impactCount,[](auto a,auto b){return a.first>b.first;});
  for(unsigned i=0;i<impactCount;++i) upload[headCount+cloudCount+i]=record(blasts[order[i].second],origin,1);
  const unsigned records=headCount+cloudCount+impactCount;
  if(!records)return;
  glNamedBufferSubData(buffer,0,GLsizeiptr(records*sizeof(GpuRecord)),upload.data());++stats.uploads;
  glBindBufferBase(GL_SHADER_STORAGE_BUFFER,6,buffer);
  glBindVertexArray(vao);glDisable(GL_CULL_FACE);glEnable(GL_BLEND);glEnable(GL_DEPTH_TEST);
  glBlendEquation(GL_FUNC_ADD);
  glBindTextureUnit(0,engine->renderingEngine->getFrameBuffer()->getPosition());glBindSampler(0,0);
  if(!depthWrite||*depthWrite){if(depthWrite)*depthWrite=false;glDepthMask(GL_FALSE);}
  setup(particles,particleLoc,origin);
  glBlendFuncSeparate(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA,GL_ZERO,GL_ONE);
  glProgramUniform1i(particles->getProgram(),particleLoc.pass,0);
  if(cloudCount)
  {
   glProgramUniform1ui(particles->getProgram(),particleLoc.offset,headCount);
   glDrawArraysInstanced(GL_TRIANGLES,0,6*8,cloudCount);++stats.drawCalls;
  }
  if(impactCount)
  {
   glProgramUniform1ui(particles->getProgram(),particleLoc.offset,headCount+cloudCount);
   glDrawArraysInstanced(GL_TRIANGLES,0,6*64,impactCount);++stats.drawCalls;
   glBlendFuncSeparate(GL_ONE,GL_ONE,GL_ZERO,GL_ONE);
   glProgramUniform1i(particles->getProgram(),particleLoc.pass,1);
   glDrawArraysInstanced(GL_TRIANGLES,0,6*64,impactCount);++stats.drawCalls;
  }
  if(headCount)
  {
   setup(flames,flameLoc,origin);glBlendFuncSeparate(GL_ONE,GL_ONE,GL_ZERO,GL_ONE);
   glDrawArraysInstanced(GL_TRIANGLES,0,FlameSegments*6,headCount*FlameStrands);++stats.drawCalls;
  }
 }
};

MeteorShowerEffects::MeteorShowerEffects():m(std::make_unique<Impl>()){}
MeteorShowerEffects::~MeteorShowerEffects(){release();}
bool MeteorShowerEffects::initialize(const ptrClass* engine,const Ge::CameraRelativeModelFrame* relativeFrame)
{
 release();m->error.clear();
 if(!engine||!engine->renderingEngine||!engine->graphiquePipelineManager||!engine->gdm)
 {m->error="Meteor effects require initialized rendering services.";return false;}
 m->engine=engine;m->frame=relativeFrame;
 const RenderState state;
 Ge::ShaderCacheOptions cache;cache.enabled=true;
 auto build=[&](const char* name){return engine->graphiquePipelineManager->createPipeline(
  std::string(ShaderRoot)+name+".fs.glsl",std::string(ShaderRoot)+name+".vs.glsl",false,true,true,2,"",cache);};
 m->particles=build("meteor_particles");m->flames=build("meteor_flame");
 if(!m->particles||!m->particles->isValid()||!m->flames||!m->flames->isValid())
 {m->error="Meteor effect shaders failed: "+(m->particles?m->particles->getLastError():"missing particle pipeline")+" "+(m->flames?m->flames->getLastError():"missing flame pipeline");m->release();return false;}
 auto locations=[](GLuint p){Impl::Locations l;
  l.origin=glGetUniformLocation(p,"uWorldOrigin");l.resolution=glGetUniformLocation(p,"uInvResolution");
  l.atmosphere=glGetUniformLocation(p,"uAtmosphereActive");l.pass=glGetUniformLocation(p,"uPass");
  l.offset=glGetUniformLocation(p,"uOffset");l.time=glGetUniformLocation(p,"uTime");return l;};
 m->particleLoc=locations(m->particles->getProgram());m->flameLoc=locations(m->flames->getProgram());
 glCreateVertexArrays(1,&m->vao);glCreateBuffers(1,&m->buffer);
 if(!m->vao||!m->buffer){m->error="Unable to allocate meteor effect buffers.";m->release();return false;}
 glNamedBufferData(m->buffer,sizeof(m->upload),nullptr,GL_DYNAMIC_DRAW);m->stats.bufferBytes=sizeof(m->upload);
 return true;
}
void MeteorShowerEffects::update(float seconds,const FlightEmitter* flights,std::size_t count,const glm::vec3& wind,const glm::dvec3& listener)
{
 if(!m->particles)return;
 const float dt=bound(seconds,0,30,0);if(finite(listener))m->listener=listener;
 m->seconds+=dt;m->windDisplacement+=glm::dvec3(limit(wind,150.f))*double(dt);
 for(auto& cloud:m->smoke)if(cloud.age>=0){cloud.age+=dt;if(cloud.age>=cloud.life){cloud.age=-1;--m->stats.smokeKnots;}}
 for(auto& cloud:m->blasts)if(cloud.age>=0){cloud.age+=dt;if(cloud.age>=cloud.life)cloud.age=-1;}
 for(auto& head:m->heads)head.seen=false;
 count=flights?std::min(count,std::size_t(MaxFlights)):0;
 for(std::size_t i=0;i<count;++i)
 {
  FlightEmitter value=flights[i];
  if(!value.id||!finite(value.position)||!finite(value.velocity))continue;
  value.diameter=bound(value.diameter,20,1000,20);value.strength=bound(value.strength,0,2,1);value.velocity=limit(value.velocity,3000);
  if(value.strength<=0||glm::length(value.velocity)<1)continue;
  Impl::Head* slot=nullptr;
  for(auto& head:m->heads)if(head.value.id==value.id){slot=&head;break;}
  if(!slot)for(auto& head:m->heads)if(!head.value.id){slot=&head;break;}
  if(!slot){++m->stats.dropped;continue;}
  const bool born=!slot->value.id;
  slot->seen=true;slot->previous=born?value.position:slot->value.position;
  slot->value=value;slot->interval+=dt;
  const double distance=glm::length(value.position-m->listener);
  const float spacingInterval=std::clamp(value.diameter*.40f/std::max(glm::length(value.velocity),1.f),.065f,.24f);
  const float interval=spacingInterval*(distance>8000?3.f:distance>3500?1.7f:1.f);
  if(born){m->newSmoke(value,value.position);slot->interval=0;}
  else if(slot->interval>=interval)
  {
   // At most four knots after a slow frame; no unbounded catch-up burst.
   const unsigned samples=std::min(unsigned(slot->interval/interval),4u);
   for(unsigned j=0;j<samples;++j)m->newSmoke(value,glm::mix(slot->previous,value.position,double(j+1)/double(samples)));
   slot->interval=std::fmod(slot->interval,interval);
  }
 }
 for(auto& head:m->heads)if(!head.seen)head={};
 m->recount();
}
bool MeteorShowerEffects::impact(const ImpactEffect& source,const glm::dvec3& listener)
{
 if(!m->particles||!source.id||!finite(source.position)||!finite(listener))return false;
 for(auto id:m->impactIds)if(id==source.id)return false;
 m->impactIds[m->nextImpactId++%m->impactIds.size()]=source.id;
 const float diameter=bound(source.diameter,20,1000,20),strength=bound(source.strength,0,2,1);
 const double distance=glm::length(source.position-listener);
 Endurance::CameraImpact shake;
 shake.position=source.position;shake.radius=3.f*std::clamp(1800.f+diameter*22.f,2000.f,23800.f);
 shake.duration=2.f*(2.2f+diameter*.007f);shake.strength=(.7f+std::sqrt(diameter/20.f)*.6f)*strength;
 shake.intensityMultiplier=2.f;
 shake.frequency=std::clamp(5.f-diameter*.006f,1.7f,5.f);shake.seed=source.seed;
 bool admitted=Endurance::sceneCameraEffects().emitImpact(shake);
 if(distance>18000.0||strength<=0)return admitted;
 auto* slot=&m->blasts.front();
 for(auto& cloud:m->blasts)if(cloud.age<0){slot=&cloud;break;}
 if(slot->age>=0)
 {
  slot=&*std::max_element(m->blasts.begin(),m->blasts.end(),[](const Impl::Cloud&a,const Impl::Cloud&b){return a.age/a.life<b.age/b.life;});
  if(slot->age/slot->life<.55f){++m->stats.dropped;return admitted;}
 }
 slot->position=source.position;slot->birthWind=m->windDisplacement;slot->direction=unit(source.normal,{0,1,0});
 slot->velocity=glm::vec3(0);slot->age=0;slot->life=8.f+diameter*.012f;slot->diameter=diameter;slot->strength=strength;slot->seed=source.seed;
 ++m->stats.emittedImpacts;m->recount();return true;
}
bool MeteorShowerEffects::active() const{return m->stats.flights||m->stats.smokeKnots||m->stats.impacts;}
void MeteorShowerEffects::clear(){m->clear();}
void MeteorShowerEffects::release(){m->release();}
MeteorShowerEffects::Stats MeteorShowerEffects::stats()const{return m->stats;}
const std::string& MeteorShowerEffects::error()const{return m->error;}
}
