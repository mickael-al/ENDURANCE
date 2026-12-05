#ifndef ENDURANCE_COLOSSUS_GPU_TEST_HELPERS_HPP
#define ENDURANCE_COLOSSUS_GPU_TEST_HELPERS_HPP
#include "ProceduralColossusGpu.hpp"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>
namespace ColossusTests
{
inline std::string shaderDirectory()
{
    const char* configured=std::getenv("ENDURANCE_COLOSSUS_SHADER_DIR");
    return configured && *configured ? configured : "../Asset/Shader/Colossus";
}
inline EnduranceColossus::GpuSurface extract(EnduranceColossus::Params params)
{
    EnduranceColossus::ColossusGpuGenerator gpu;
    if(!gpu.start(params,shaderDirectory())) throw std::runtime_error("GPU start: "+gpu.error());
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(20);
    auto report=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(gpu.busy())
    {
        gpu.tick();
        const auto now=std::chrono::steady_clock::now();
        if(now>deadline) throw std::runtime_error("GPU generation timeout: "+gpu.status());
        if(now>report)
        {
            std::cout<<"GPU "<<params.resolution<<"^3 "<<gpu.status()<<" ("<<int(gpu.progress()*100)<<"%)\n"<<std::flush;
            report=now+std::chrono::seconds(20);
        }
        if(gpu.busy()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EnduranceColossus::GpuSurface result;
    if(!gpu.takeResult(result)) throw std::runtime_error("GPU generation: "+gpu.error());
    return result;
}
inline EnduranceColossus::Colossus generate(EnduranceColossus::Params params)
{ return EnduranceColossus::buildColossus(extract(params)); }
}
#endif
