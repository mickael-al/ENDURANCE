#!/usr/bin/env python3
"""Exercise native colossus skin/relative/shadow shaders on real EGL OpenGL."""
import ctypes as C
import math
from pathlib import Path
import struct
import sys

ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'Tests/Atmosphere'))
from gl_support import AtmosphereGL, shader_source
I=(1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.,0.,0.,0.,0.,1.)
# Quarter turn about Z, scale1000, then local translation.
MODEL=(0.,1000.,0.,0.,-1000.,0.,0.,0.,0.,0.,1000.,0.,8.,-1.,2.,1.)
BONE=(*I[:12],.3,.4,0.,1.)


def main():
    with AtmosphereGL() as gl:
        print(f'OpenGL {gl.version}; {gl.renderer}',flush=True)
        for name,signature in {
            'glEnable':(None,C.c_uint),'glEnableVertexAttribArray':(None,C.c_uint),
            'glVertexAttribPointer':(None,C.c_uint,C.c_int,C.c_uint,C.c_ubyte,C.c_int,C.c_void_p),
            'glBeginTransformFeedback':(None,C.c_uint),'glEndTransformFeedback':(None,),
        }.items(): gl._fn(name,*signature)
        shaders=ROOT/'Asset/Shader'
        for define in ('','#define GE_CAMERA_RELATIVE'):
            gl.compile([(0x8B31,shader_source(shaders/'Colossus/rock.vs.glsl',define)),
                        (0x8B30,shader_source(shaders/'Colossus/rock.fs.glsl',define))],'rock native/relative')
        programs={}
        for relative in (False,True):
            define='#define GE_CAMERA_RELATIVE' if relative else ''
            programs[relative,False]=gl.compile([(0x8B31,shader_source(shaders/'Colossus/rock.vs.glsl',define))],
                'colossus skin',('gl_Position','worldNormal','localPosition'))
            programs[relative,True]=gl.compile([(0x8B31,shader_source(shaders/'opaque_skinned_shadow.vs.glsl',define))],
                'colossus shadow',('gl_Position',))
        camera=gl.buffer(struct.pack('<52f',0.,0.,0.,0.,*I,*I,*I),0)
        shadow_camera=gl.buffer(struct.pack('<20f',*I,0.,0.,0.,0.))
        object_buffer=gl.buffer(struct.pack('<16fi12x',*MODEL,0),1)
        gl.buffer(struct.pack('<16f',*([1.]*16)),2)
        gl.buffer(struct.pack('<32f',*I,*BONE),4)
        gl.buffer(struct.pack('<I',0),5)
        relative_buffer=gl.buffer(224,7)
        # Authored point, joint1 full weight, packed native vertex layout.
        data=struct.pack('<9f3I2f',.2,.5,-.1,0.,1.,0.,1.,0.,0.,0x01010101,65535,0,.5,.5)
        vao=C.c_uint(); gl.glGenVertexArrays(1,C.byref(vao));gl.arrays.append(vao.value);gl.glBindVertexArray(vao.value)
        tex=gl.texture((1,1),value=0.)
        fbo=C.c_uint();gl.glGenFramebuffers(1,C.byref(fbo));gl.framebuffers.append(fbo.value)
        gl.glBindFramebuffer(0x8D40,fbo.value);gl.glFramebufferTexture2D(0x8D40,0x8CE0,0x0DE1,tex,0)
        gl.glDrawBuffers(1,(C.c_uint*1)(0x8CE0))
        assert gl.glCheckFramebufferStatus(0x8D40)==0x8CD5
        vbo=gl.buffer(data);gl.glBindBuffer(0x8892,vbo)
        for location,count,offset in ((0,3,0),(1,3,12),(2,3,24),(3,3,36),(4,2,48)):
            gl.glEnableVertexAttribArray(location);gl.glVertexAttribPointer(location,count,0x1406,False,56,C.c_void_p(offset))
        capture=gl.buffer(40)
        def draw(relative,shadow):
            program=programs[relative,shadow]
            gl.bind(shadow_camera if shadow else camera,0)
            gl.glUseProgram(program);gl.uniform(program,'offsetUbo','1i',0);gl.uniform(program,'offsetShadow','1i',0)
            gl.glBindBufferBase(0x8C8E,0,capture);gl.glEnable(0x8C89);gl.glBeginTransformFeedback(0)
            gl.glDrawArrays(0,0,1);gl.glEndTransformFeedback();gl.glDisable(0x8C89)
            gl.glMemoryBarrier(gl.ALL_BARRIER_BITS);gl.check('colossus transform feedback')
            n=4 if shadow else 10
            return struct.unpack('<'+str(n)+'f',gl.read(capture,n*4))
        def close(a,b,tolerance=.0002):
            assert all(math.isfinite(x) for x in a),a
            assert max(abs(x-y) for x,y in zip(a,b))<tolerance,(a,b)
        for origin in ((0.,0.,0.),(1.e6+.125,-1.e6+.375,1.e6+.625)):
            absolute=list(MODEL)
            for i in range(3): absolute[12+i]+=origin[i]
            gl.write(object_buffer,struct.pack('<16fi12x',*absolute,0))
            gl.write(relative_buffer,struct.pack('<36f4I16f',*MODEL,*MODEL,*origin,0.,1,0,0,0,*I))
            visible=draw(True,False);shadow=draw(True,True)
            close(visible[:4],(-892.,499.,-98.,1.))
            close(visible[:4],shadow)
            close(visible[4:7],(-1.,0.,0.));close(visible[7:],(.2,.5,-.1))
            if origin==(0.,0.,0.):
                close(visible,draw(False,False));close(shadow,draw(False,True))
        print('PASS native/relative rock pipelines, packed skin, 1000x scale, 1000km translation, shadow agreement')

if __name__=='__main__': main()
