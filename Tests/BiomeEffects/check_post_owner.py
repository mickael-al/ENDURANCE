#!/usr/bin/env python3
"""Validate actual PostProcess target ownership and pass routing on EGL.

Leaf passes are recorded test doubles; target allocation, resizing, ordering,
ping-pong decisions and release execute the unmodified production owner.
The screen shader/leaf implementation is tested separately by check_screen_effects.
"""
from pathlib import Path
import sys, tempfile, subprocess, os, ctypes as C
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'Tests/BiomeEffects'))
from check_screen_effects import SERVICES as BASE, AtmosphereGL

HARNESS=r'''
#include <vector>
#include <array>
#include <string>
#include <iostream>
#include <stdexcept>
#include <algorithm>
#include <filesystem>
#include <limits>
#include <cmath>
#include "glcore.hpp"
#define protected public
#define private public
#include "PostProcess.hpp"
#include "Bloom.hpp"
#include "Fog.hpp"
#include "VolumetricFog.hpp"
#include "DepthOfField.hpp"
#include "ColorTint.hpp"
#undef private
#undef protected
#include "Engine.hpp"
#include "GraphicsDataMisc.hpp"
#include "ShapeBuffer.hpp"
#include "GraphiquePipelineManager.hpp"
struct Call{const char*name;unsigned dst,src;};
static std::vector<Call> calls;
static void require(bool condition,const char*message){if(!condition)throw std::runtime_error(message);}
static void record(const char*name,unsigned dst,unsigned src){
 if(dst){glBindFramebuffer(GL_FRAMEBUFFER,dst);GLint attached=0;glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME,&attached);require(src!=unsigned(attached),"read/write color feedback");require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"incomplete pass output");}
 calls.push_back({name,dst,src});
}
namespace Ge{
#define SIMPLE_MODULE(Class) bool Class::initialize(GraphicsDataMisc*){return true;} void Class::release(){} void Class::resize(int,int){} void Class::onGui(PPSetting*,PPSetting*){}
SIMPLE_MODULE(Bloom)
SIMPLE_MODULE(Fog)
SIMPLE_MODULE(VolumetricFog)
SIMPLE_MODULE(DepthOfField)
SIMPLE_MODULE(ColorTint)
void Bloom::compute(unsigned,unsigned texture,unsigned,ShapeBuffer*,PPSetting*){record("bloom",m_outputFrameBuffer,texture);}
void Fog::compute(unsigned,unsigned,unsigned,ShapeBuffer*,PPSetting*){}
void VolumetricFog::compute(unsigned,unsigned,unsigned,ShapeBuffer*,PPSetting*){}
void DepthOfField::compute(unsigned dst,unsigned src,unsigned,ShapeBuffer*,PPSetting*){record("dof",dst,src);}
void ColorTint::compute(unsigned dst,unsigned src,unsigned,ShapeBuffer*,PPSetting*){record("tint",dst,src);}
bool EnvironmentScreenEffects::initialize(GraphicsDataMisc*){return true;}
void EnvironmentScreenEffects::release(){}
void EnvironmentScreenEffects::setState(const EnvironmentScreenState&s){m_state=s;}
bool EnvironmentScreenEffects::requested()const noexcept{return m_state.heat>0;}
void EnvironmentScreenEffects::compute(unsigned dst,unsigned src,unsigned,ShapeBuffer*,PPSetting*){record("environment",dst,src);}
}
static GLint textureWidth(unsigned id){if(!id)return 0;glBindTexture(GL_TEXTURE_2D,id);GLint result=0;glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&result);return result;}
extern "C" __attribute__((visibility("default"))) int run_post_check(const char* root){
 try{
 glewExperimental=GL_TRUE;auto status=glewInit();require(status==GLEW_OK||status==GLEW_ERROR_NO_GLX_DISPLAY,"glewInit");while(glGetError()!=GL_NO_ERROR){}
 std::filesystem::current_path(std::filesystem::path(root)/"ENDURANCE");
 Ge::GraphiquePipelineManager manager;Ge::Engine::pointers.graphiquePipelineManager=&manager;
 GraphicsDataMisc graphics;graphics.str_width=64;graphics.str_height=32;Ge::Camera camera;graphics.current_camera=&camera;
 SettingManager settings;Ge::Engine::pointers.settingManager=&settings;
 Ge::PostProcess pp;Ge::ShapeBuffer quad;require(pp.initialize(&graphics),"PP initialization");

 // Draw the actual final-overlay shader onto a hostile caller target/state.
 GLuint vao=0,vbo=0,ibo=0,target=0,fbo=0,query=0;
 const float positions[]={-1,-1,0,1,-1,0,1,1,0,-1,1,0};
 const unsigned indices[]={0,1,2,0,2,3};
 glGenVertexArrays(1,&vao);glBindVertexArray(vao);quad.vao=vao;
 glGenBuffers(1,&vbo);glBindBuffer(GL_ARRAY_BUFFER,vbo);glBufferData(GL_ARRAY_BUFFER,sizeof(positions),positions,GL_STATIC_DRAW);
 glEnableVertexAttribArray(0);glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,0,nullptr);
 glGenBuffers(1,&ibo);glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,ibo);glBufferData(GL_ELEMENT_ARRAY_BUFFER,sizeof(indices),indices,GL_STATIC_DRAW);quad.ibo=ibo;
 glGenTextures(1,&target);glBindTexture(GL_TEXTURE_2D,target);glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA32F,64,32,0,GL_RGBA,GL_FLOAT,nullptr);
 glGenFramebuffers(1,&fbo);glBindFramebuffer(GL_FRAMEBUFFER,fbo);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,target,0);
 require(glCheckFramebufferStatus(GL_FRAMEBUFFER)==GL_FRAMEBUFFER_COMPLETE,"fade fixture framebuffer");
 glGenQueries(1,&query);
 for(float opacity: {0.f,.25f,.5f,1.f,-1.f,2.f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}){
  glDisable(GL_SCISSOR_TEST);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glClearColor(.2f,.4f,.8f,1.f);glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_SCISSOR_TEST);glScissor(0,0,0,0);glEnable(GL_DEPTH_TEST);glEnable(GL_CULL_FACE);glDisable(GL_BLEND);
  glBlendFuncSeparate(GL_ONE,GL_ZERO,GL_ONE,GL_ZERO);glBlendEquationSeparate(GL_MAX,GL_MIN);
  glColorMask(GL_FALSE,GL_TRUE,GL_FALSE,GL_TRUE);glPolygonMode(GL_FRONT_AND_BACK,GL_LINE);glViewport(2,3,7,9);
  pp.setScreenFade(opacity);glBeginQuery(GL_PRIMITIVES_GENERATED,query);pp.renderScreenFade(&quad,fbo);glEndQuery(GL_PRIMITIVES_GENERATED);
  unsigned primitives=0;glGetQueryObjectuiv(query,GL_QUERY_RESULT,&primitives);
  require(primitives==(pp.screenFade()>0 ? 2u:0u),"inactive fade draws or active fade missing");
  require(glIsEnabled(GL_SCISSOR_TEST)&&glIsEnabled(GL_DEPTH_TEST)&&glIsEnabled(GL_CULL_FACE)&&!glIsEnabled(GL_BLEND),"fade changed caller enables");
  GLint view[4];glGetIntegerv(GL_VIEWPORT,view);require(view[0]==2&&view[1]==3&&view[2]==7&&view[3]==9,"fade changed caller viewport");
  GLboolean mask[4];glGetBooleanv(GL_COLOR_WRITEMASK,mask);require(!mask[0]&&mask[1]&&!mask[2]&&mask[3],"fade changed caller write mask");
  GLint state[2];glGetIntegerv(GL_POLYGON_MODE,state);require(state[0]==GL_LINE&&state[1]==GL_LINE,"fade changed polygon mode");
  glGetIntegerv(GL_BLEND_SRC_RGB,state);require(state[0]==GL_ONE,"fade changed blend factor");
  glGetIntegerv(GL_BLEND_EQUATION_RGB,state);require(state[0]==GL_MAX,"fade changed blend equation");
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,state);require(unsigned(state[0])==fbo,"fade changed caller framebuffer");
  std::vector<float> pixels(64*32*4);glBindTexture(GL_TEXTURE_2D,target);glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_FLOAT,pixels.data());
  const float expected=std::isfinite(opacity)?std::clamp(opacity,0.f,1.f):0.f;
  require(pp.screenFade()==expected,"invalid opacity was not clamped");
  for(std::size_t i=0;i<pixels.size();i+=4)for(unsigned c=0;c<4;++c){
   const float source[]={.2f,.4f,.8f,1.f};const float wanted=c==3?1.f:source[c]*(1.f-expected);
   require(std::abs(pixels[i+c]-wanted)<1e-6f,"fade did not cover final scene exactly");
  }
  require(pp.m_postTextures[0]==0&&pp.m_postTextures[1]==0,"fade allocated post targets");
 }
 pp.setScreenFade(0);glDisable(GL_SCISSOR_TEST);glDisable(GL_DEPTH_TEST);glDisable(GL_CULL_FACE);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
 glBindFramebuffer(GL_FRAMEBUFFER,0);glDeleteFramebuffers(1,&fbo);glDeleteTextures(1,&target);glDeleteQueries(1,&query);
 glDeleteBuffers(1,&vbo);glDeleteBuffers(1,&ibo);glDeleteVertexArrays(1,&vao);quad.vao=quad.ibo=0;
 auto draw=[&]{calls.clear();pp.compute(0,0,0,&quad);require(!calls.empty(),"missing bloom presentation");};
 draw();require(calls.size()==1&&calls[0].dst==0,"disabled routing");require(pp.m_postTextures[0]==0&&pp.m_postTextures[1]==0,"disabled target allocation");
 Ge::EnvironmentScreenState env;env.heat=.5f;pp.setEnvironmentEffects(env);draw();
 require(calls.size()==2&&calls[0].dst==pp.m_postFrameBuffers[0]&&calls[1].dst==0&&calls[1].src==pp.m_postTextures[0],"one pass routing");
 require(textureWidth(pp.m_postTextures[0])==64,"first target allocation");require(textureWidth(pp.m_postTextures[1])==0,"single pass allocated second target storage");
 const auto first=pp.m_postTextures[0];
 graphics.str_width=37;graphics.str_height=21;pp.resize(37,21);draw();require(textureWidth(first)==37&&textureWidth(pp.m_postTextures[1])==0,"single-pass resize allocated second storage");
 pp.m_setting->depth_of_field=true;draw();require(pp.m_postTextures[0]==first,"second-target upgrade replaced first");
 require(calls.size()==3&&std::string(calls[1].name)=="dof"&&calls[1].src==first&&calls[1].dst==pp.m_postFrameBuffers[1]&&calls[2].src==pp.m_postTextures[1]&&calls[2].dst==0,"two pass routing");
 require(textureWidth(pp.m_postTextures[1])==37,"second target allocation");const auto second=pp.m_postTextures[1];
 pp.m_setting->color_tint=true;draw();require(calls.size()==4&&calls[2].dst==pp.m_postFrameBuffers[0]&&calls[2].src==second&&calls[3].src==first&&calls[3].dst==0,"three pass ping-pong");
 pp.m_setting->depth_of_field=false;pp.m_setting->color_tint=false;draw();require(calls.size()==2&&calls[1].src==first&&pp.m_postTextures[1]==second,"two to one routing or unnecessary discard");
 graphics.str_width=91;graphics.str_height=47;pp.resize(91,47);draw();require(textureWidth(first)==91,"first-target resize");
 pp.m_setting->color_tint=true;draw();require(textureWidth(second)==91&&calls.size()==3&&calls[1].dst==pp.m_postFrameBuffers[1]&&calls[2].src==second,"reuse second target after single-pass resize");
 pp.clearEnvironmentEffects();draw();require(calls.size()==2&&calls[1].dst==0&&calls[1].src==first,"tint-only routing");
 pp.m_setting->color_tint=false;draw();require(calls.size()==1&&calls[0].dst==0,"return to disabled routing");
 graphics.str_width=0;calls.clear();pp.compute(0,0,0,&quad);require(calls.empty(),"zero-sized compute issued pass");
 pp.release();require(manager.owned.empty(),"fade pipeline leaked");require(pp.screenFade()==0.f,"release retained screen fade");require(!glIsTexture(first)&&!glIsTexture(second),"post targets leaked");require(pp.m_postTextures[0]==0&&pp.m_postTextures[1]==0,"release did not clear handles");
 require(glGetError()==GL_NO_ERROR,"OpenGL error");
 std::cout<<"PASS production PostProcess owner: exact final fade 0/.25/.5/1, invalid opacity, GL state restore, no fade target allocation; inactive no allocation, lazy 1->2 target storage, 0/1/2/3 pass routing without feedback, 2->1 reuse, odd resize/re-enable, release"<<std::endl;
 return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<std::endl;return 1;}
}
'''

def main():
    with tempfile.TemporaryDirectory(prefix='endurance-post-owner-') as temporary:
        directory=Path(temporary)
        services=dict(BASE)
        services['PointeurClass.hpp']='''#pragma once
    namespace Ge { class GraphiquePipelineManager; }
    class SettingManager { public: float gamma=2.2f;float* getGammaAddr(){return &gamma;} };
    struct ptrClass { Ge::GraphiquePipelineManager* graphiquePipelineManager=nullptr; SettingManager* settingManager=nullptr; };
    '''
        services['Debug.hpp']=services['Debug.hpp'].replace('float*,float)', 'float*,float=0.f)').replace(' inline void TreePop()', ' inline void TextUnformatted(const char*) {}\n inline void TreePop()')
        for name,source in services.items():(directory/name).write_text(source)
        harness=directory/'post_owner.cpp';harness.write_text(HARNESS)
        library=directory/'post_owner.so'
        command=[os.environ.get('CXX','c++'),'-std=c++17','-O1','-fPIC','-shared','-DGLEW_NO_GLU','-pthread','-fvisibility=hidden']
        for path in (directory,ROOT/'ANTAGONIZ/Header/Rendering/Shader',ROOT/'ANTAGONIZ/Header/Interface',ROOT/'ANTAGONIZ/Header/Struct',ROOT/'ThirdParty',ROOT/'ThirdParty/glm'):
            command+=['-I',str(path)]
        command += [str(harness),str(ROOT/'ANTAGONIZ/Source/Rendering/Shader/PostProcess.cpp'),str(ROOT/'ANTAGONIZ/Source/Rendering/Shader/ShaderCompilation.cpp'),str(ROOT/'ANTAGONIZ/Source/Rendering/Shader/ShaderBinaryCache.cpp'),'-l:libGLEW.so.2.2','-l:libGL.so.1','-l:libEGL.so.1','-ldl','-Wl,-z,defs','-o',str(library)]
        subprocess.run(command,check=True)
        with AtmosphereGL() as gl:
            api=C.CDLL(str(library));api.run_post_check.restype=C.c_int;api.run_post_check.argtypes=[C.c_char_p]
            result=api.run_post_check(str(ROOT).encode())
            gl.check('post owner integration')
            if result:raise SystemExit(result)

if __name__=='__main__':main()
