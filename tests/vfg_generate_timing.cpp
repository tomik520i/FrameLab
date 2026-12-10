// Measures how long each step of Vfg::generate() blocks the calling thread,
// with the same per-frame flow as FrameLab: D3D11 upload of the capture frame,
// VFG input from that texture, generate, poll, and a D3D11 copy of the output.
// Usage: vfg_generate_timing_test <runtime folder> [width height frames]
#include "Vfg.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

static double ms(){return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();}
struct Stat {std::vector<double> v;void add(double x){v.push_back(x);}
 void print(const char* name){if(v.empty())return;auto s=v;std::sort(s.begin(),s.end());double sum=0;for(double x:s)sum+=x;
  std::printf("%-14s mean %6.2f  p50 %6.2f  p95 %6.2f  max %6.2f ms\n",name,sum/s.size(),s[s.size()/2],s[size_t(s.size()*.95)],s.back());}};

int main(int argc,char** argv){
 setvbuf(stdout,nullptr,_IONBF,0);
 if(argc<2){std::printf("usage: %s <runtime folder> [width height frames]\n",argv[0]);return 2;}
 const unsigned w=argc>3?unsigned(std::atoi(argv[2])):2560,h=argc>3?unsigned(std::atoi(argv[3])):1440,frames=argc>4?unsigned(std::atoi(argv[4])):120;
 try{
  Graphics g;g.initDevice();Texture source[2],output,copy;for(auto& t:source)t.create(g.device.Get(),w,h);output.create(g.device.Get(),w,h);copy.create(g.device.Get(),w,h);
  Vfg::threadedRun=GetEnvironmentVariableW(L"VFG_INLINE_RUN",nullptr,0)==0;std::printf("run: %s\n",Vfg::threadedRun?"worker thread":"inline");
  Vfg vfg;vfg.initialize(g.device.Get(),output.texture.Get(),w,h,0,argv[1],true);
  std::vector<unsigned> pixels(size_t(w)*h);
  Stat update,upload,generate,map,run,unmap,complete,gpu;
  unsigned current=0;
  for(unsigned frame=0;frame<frames;++frame){
   for(unsigned y=0;y<h;y+=4)for(unsigned x=0;x<w;++x)pixels[size_t(y)*w+x]=0xff000000u|(((x+frame*7)%256)<<16)|(((y+frame*3)%256)<<8)|(frame%256);
   current=1-current;
   double t=ms();g.context->UpdateSubresource(source[current].texture.Get(),0,nullptr,pixels.data(),w*4,0);update.add(ms()-t);
   t=ms();vfg.upload(source[current].texture.Get(),current);upload.add(ms()-t);
   if(!frame)continue;
   t=ms();vfg.generate(current,false,1,2);const double started=ms();generate.add(started-t);
   while(!vfg.ready()){if(ms()-started>2000)throw std::runtime_error("VFG timeout");std::this_thread::sleep_for(std::chrono::microseconds(200));}
   auto timing=vfg.lastTiming();map.add(timing.mapMs);run.add(timing.runMs);unmap.add(timing.unmapMs);
   complete.add(ms()-started);gpu.add(vfg.gpuMs());
   g.context->CopyResource(copy.texture.Get(),output.texture.Get()); // like enqueueImage
   std::this_thread::sleep_for(std::chrono::milliseconds(8));       // ~50 fps pacing with other work
  }
  std::printf("%ux%u, %u frames\n",w,h,frames);
  update.print("UpdateSubres");upload.print("VFG upload");generate.print("generate()");map.print("  map output");run.print("  run");unmap.print("  output copy");complete.print("to ready");gpu.print("VFG GPU");
  return 0;
 }catch(const std::exception& e){std::printf("FAIL %s\n",e.what());return 1;}
}
