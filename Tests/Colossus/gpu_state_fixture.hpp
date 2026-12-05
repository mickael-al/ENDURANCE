#ifndef ENDURANCE_COLOSSUS_GPU_STATE_FIXTURE_HPP
#define ENDURANCE_COLOSSUS_GPU_STATE_FIXTURE_HPP
// Exercise the real compute backend while the caller owns nontrivial GL state.
inline EnduranceColossus::GpuSurface extractWithHostileState(const EnduranceColossus::Params& params)
{
    GLuint buffers[2]{},textures[2]{},samplers[2]{};
    GLuint shader=glCreateShader(GL_COMPUTE_SHADER),program=glCreateProgram();
    const char* text="#version 450 core\nlayout(local_size_x=1) in; void main() {}\n";
    glShaderSource(shader,1,&text,nullptr); glCompileShader(shader);
    glAttachShader(program,shader); glLinkProgram(program); glDeleteShader(shader);
    GLint linked=0; glGetProgramiv(program,GL_LINK_STATUS,&linked);
    require(linked==GL_TRUE,"Cannot prepare caller compute program");
    GLint alignment=0; glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT,&alignment);
    alignment=std::max(alignment,256);
    glCreateBuffers(2,buffers); glNamedBufferData(buffers[0],alignment*8,nullptr,GL_STATIC_DRAW);
    glNamedBufferData(buffers[1],256,nullptr,GL_STATIC_DRAW);
    for(GLuint i=0;i<4;++i) glBindBufferRange(GL_SHADER_STORAGE_BUFFER,i,buffers[0],alignment*(i+1),alignment);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,buffers[1]);
    glCreateTextures(GL_TEXTURE_3D,1,textures); glTextureStorage3D(textures[0],1,GL_R32F,4,4,4);
    glCreateTextures(GL_TEXTURE_2D,1,textures+1); glTextureStorage2D(textures[1],1,GL_RGBA32F,4,4);
    glBindTextureUnit(0,textures[0]); glBindTextureUnit(1,textures[1]);
    glCreateSamplers(2,samplers); glBindSampler(0,samplers[0]); glBindSampler(1,samplers[1]);
    glBindImageTexture(0,textures[0],0,GL_FALSE,1,GL_READ_ONLY,GL_R32F);
    glActiveTexture(GL_TEXTURE7); glUseProgram(program);
    const auto check=[&]() {
        GLint value=0;
        glGetIntegerv(GL_CURRENT_PROGRAM,&value); require(GLuint(value)==program,"GPU generation leaked current program");
        glGetIntegerv(GL_ACTIVE_TEXTURE,&value); require(value==GL_TEXTURE7,"GPU generation leaked active texture");
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING,&value); require(GLuint(value)==buffers[1],"GPU generation leaked generic SSBO binding");
        for(GLuint i=0;i<4;++i)
        {
            GLint64 offset=0,size=0;
            glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING,i,&value);
            require(GLuint(value)==buffers[0],"GPU generation leaked indexed SSBO binding");
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START,i,&offset);
            glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE,i,&size);
            require(offset==alignment*(i+1) && size==alignment,"GPU generation lost caller SSBO range");
        }
        glGetIntegeri_v(GL_IMAGE_BINDING_NAME,0,&value); require(GLuint(value)==textures[0],"GPU generation leaked image texture");
        glGetIntegeri_v(GL_IMAGE_BINDING_LAYERED,0,&value); require(value==GL_FALSE,"GPU generation leaked layered image state");
        glGetIntegeri_v(GL_IMAGE_BINDING_LAYER,0,&value); require(value==1,"GPU generation leaked image layer");
        glGetIntegeri_v(GL_IMAGE_BINDING_ACCESS,0,&value); require(value==GL_READ_ONLY,"GPU generation leaked image access");
        glGetIntegeri_v(GL_IMAGE_BINDING_FORMAT,0,&value); require(value==GL_R32F,"GPU generation leaked image format");
        for(GLuint i=0;i<2;++i)
        { glGetIntegeri_v(GL_SAMPLER_BINDING,i,&value); require(GLuint(value)==samplers[i],"GPU generation leaked sampler"); }
        glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_3D,&value);
        require(GLuint(value)==textures[0],"GPU generation leaked density texture unit");
        glActiveTexture(GL_TEXTURE1); glGetIntegerv(GL_TEXTURE_BINDING_2D,&value);
        require(GLuint(value)==textures[1],"GPU generation leaked column texture unit");
        glActiveTexture(GL_TEXTURE7);
        require(glGetError()==GL_NO_ERROR,"GPU generation produced an OpenGL error");
    };
    EnduranceColossus::GpuSurface raw;
    {
        EnduranceColossus::ColossusGpuGenerator gpu;
        require(gpu.start(params,ColossusTests::shaderDirectory()),"GPU start under caller state: "+gpu.error());
        check();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(5);
        while(gpu.busy())
        {
            gpu.tick(); check();
            require(std::chrono::steady_clock::now()<deadline,"GPU state test timed out");
            if(gpu.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        require(gpu.takeResult(raw),"GPU extraction under caller state failed: "+gpu.error()); check();
        gpu.release(); check();
    }
    glUseProgram(0); glDeleteProgram(program);
    for(GLuint i=0;i<4;++i) glBindBufferBase(GL_SHADER_STORAGE_BUFFER,i,0);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER,0);
    glBindImageTexture(0,0,0,GL_FALSE,0,GL_READ_ONLY,GL_R32F);
    for(GLuint i=0;i<2;++i) { glBindSampler(i,0); glBindTextureUnit(i,0); }
    glActiveTexture(GL_TEXTURE0);
    glDeleteBuffers(2,buffers); glDeleteTextures(2,textures); glDeleteSamplers(2,samplers);
    std::cout<<"PASS compute state preserved for every dispatch, SSBO range and image binding\n"<<std::flush;
    return raw;
}
#endif
