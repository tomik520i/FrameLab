// Runs the shadow-lift shaders on the real GPU and compares them with the CPU
// definition of the curve and of the scene measurement.
#include "ShadowLift.hpp"
#include <cstdio>
#include <fstream>
#include <cstring>
#include <vector>

static std::vector<uint8_t> readBack(Graphics& g,ID3D11ShaderResourceView* view,unsigned& w,unsigned& h){
 ComPtr<ID3D11Resource> resource;view->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;check(resource.As(&texture),"Texture");
 D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);w=d.Width;h=d.Height;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.MiscFlags=0;
 ComPtr<ID3D11Texture2D> staging;check(g.device->CreateTexture2D(&d,nullptr,&staging),"Readback");g.context->CopyResource(staging.Get(),texture.Get());
 D3D11_MAPPED_SUBRESOURCE m{};check(g.context->Map(staging.Get(),0,D3D11_MAP_READ,0,&m),"Map");std::vector<uint8_t> pixels(size_t(w)*h*4);
 for(unsigned y=0;y<h;++y)memcpy(pixels.data()+size_t(y)*w*4,static_cast<uint8_t*>(m.pData)+size_t(y)*m.RowPitch,size_t(w)*4);
 g.context->Unmap(staging.Get(),0);return pixels;
}

int main(int argc,char** argv){
 setvbuf(stdout,nullptr,_IONBF,0);
 try{
  Graphics g;g.initDevice();
  // Optional reproducible demo: single 1280x960 BGRA frame, 8 s of simulated adaptation.
  if(argc==3){
   constexpr unsigned w=1280,h=960;
   std::vector<uint8_t> input(size_t(w)*h*4);
   std::ifstream in(argv[1],std::ios::binary);
   if(!in.read(reinterpret_cast<char*>(input.data()),input.size()))throw std::runtime_error("Missing BGRA input");
   Texture frame;frame.create(g.device.Get(),w,h);
   g.context->UpdateSubresource(frame.texture.Get(),0,nullptr,input.data(),w*4,0);
   ShadowLift demo;demo.control.setMode(1);demo.control.strength=.6f;
   for(int i=0;i<=80;++i)demo.measure(g,frame.view.Get(),i*.1);
   unsigned width=0,height=0;auto result=readBack(g,demo.apply(g,frame.view.Get(),0),width,height);
   if(width!=w||height!=h||demo.control.key<0)throw std::runtime_error("Demo measurement failed");
   std::ofstream out(argv[2],std::ios::binary);
   if(!out.write(reinterpret_cast<char*>(result.data()),result.size()))throw std::runtime_error("Cannot write BGRA output");
   std::printf("Scene %.4f, applied %.4f, %s\n",demo.control.key,demo.control.applied/shadowlift::maxCurve,demo.status(false).c_str());return 0;
  }
  constexpr unsigned w=320,h=180;Texture source;source.create(g.device.Get(),w,h);
  std::vector<uint8_t> pixels(size_t(w)*h*4);
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){auto* p=&pixels[(size_t(y)*w+x)*4];p[0]=uint8_t(x*255/(w-1));p[1]=uint8_t(y*255/(h-1));p[2]=uint8_t((x+y)%256);p[3]=255;}
  g.context->UpdateSubresource(source.texture.Get(),0,nullptr,pixels.data(),w*4,0);
  ShadowLift lift;lift.control.setMode(2);lift.control.strength=1;lift.measure(g,source.view.Get(),0);
  if(lift.apply(g,source.view.Get(),0)==source.view.Get())throw std::runtime_error("Lift not applied");
  unsigned ow=0,oh=0;auto out=readBack(g,lift.apply(g,source.view.Get(),0),ow,oh);if(ow!=w||oh!=h)throw std::runtime_error("Lifted size differs");
  const float s=shadowlift::maxCurve;int worst=0;
  for(size_t i=0;i<size_t(w)*h;++i){
   const float c[3]={pixels[i*4]/255.f,pixels[i*4+1]/255.f,pixels[i*4+2]/255.f};const float v=std::max(c[0],std::max(c[1],c[2]));
   for(int k=0;k<3;++k){const float expected=v>0?c[k]*shadowlift::curve(v,s)/v:0;worst=std::max(worst,std::abs(int(out[i*4+k])-int(expected*255+.5f)));}
  }
  std::printf("lift: worst difference %d/255 (dither allows 1)\n",worst);if(worst>1)throw std::runtime_error("GPU lift differs from the CPU curve");
  if(out[0]!=0||out[1]!=0||out[2]!=0)throw std::runtime_error("Black is not black");

  // Measurement: a uniform mid gray must read back as its own luma.
  std::vector<uint8_t> gray(size_t(w)*h*4,128);g.context->UpdateSubresource(source.texture.Get(),0,nullptr,gray.data(),w*4,0);
  ShadowLift adaptive;adaptive.control.setMode(1);for(int i=0;i<5;++i)adaptive.measure(g,source.view.Get(),i*.1);
  std::printf("measure: key %.4f (expected %.4f)\n",adaptive.control.key,128/255.);
  if(std::abs(adaptive.control.key-128/255.f)>.006f)throw std::runtime_error("GPU scene key is wrong");
  std::printf("shadow lift GPU: passed\n");return 0;
 }catch(const std::exception& e){std::printf("FAIL %s\n",e.what());return 1;}
}
