#pragma once
#include "Graphics.hpp"
#include <memory>
#include <filesystem>
class Vfg {
 struct Impl;std::unique_ptr<Impl> p;
public:
 Vfg();~Vfg();
 static bool supportedAdapter(ID3D11Device* device);
 static int cudaArchitecture(ID3D11Device* device);
 void initialize(ID3D11Device* device,ID3D11Texture2D* output,unsigned width,unsigned height,unsigned mode,const std::filesystem::path& runtime,bool automaticCuts=true);
 void upload(const unsigned char* pixels,unsigned parity);
 void upload(ID3D11Texture2D* texture,unsigned parity);
 void generate(unsigned current,bool cut,unsigned index=1,unsigned multiplier=2);
 bool ready();
 float gpuMs() const;
 // CPU time of the last generate() call, by step (diagnostics).
 struct GenerateTiming {float mapMs=0,runMs=0,unmapMs=0;};
 // NvVFX_Run blocks the calling thread for most of the GPU work (~10 ms at 1440p
 // under load), even when asked to run asynchronously. By default it runs on a
 // worker thread so the caller keeps presenting; ready() finishes the output copy.
 static inline bool threadedRun=true;
 GenerateTiming lastTiming() const;
 void reset();
};
