#pragma once
#include "Graphics.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

// Adaptive shadow lift for dark scenes, the same idea as a monitor's black
// equalizer / shadow boost: only the dark tones are raised, black stays black
// and highlights (lamps, signs, neon) stay where they are. It is applied to the
// displayed image only; capture, OCR, NR, frame generation and recordings keep
// the original. The scene measurement and the controller are plain code so they
// can be tested without a GPU (tests/shadow_lift.cpp).
namespace shadowlift {

// Curve on display-encoded values: y = x + s*x*(1-x)^4.
// - y(0)=0 and y(1)=1; the slope at black is 1+s; the largest lift is at x=0.2.
// - Monotonic for s < 4.6 (the slope is lowest at x=0.4: 1-0.216*s).
// - At x=0.8 the lift is at most 0.004: bright parts of a dark scene stay put.
inline constexpr float maxCurve=3.f;
inline float curve(float x,float s){x=std::clamp(x,0.f,1.f);const float u=1.f-x;return x+s*x*u*u*u*u;}

// Scene brightness: median luma of a small BGRA thumbnail. Black bars of a
// letterboxed or pillarboxed picture are skipped, otherwise every cutscene with
// bars would count as a dark scene.
inline float sceneKey(const uint8_t* bgra,unsigned w,unsigned h,unsigned pitch){
 if(!bgra||!w||!h)return -1;
 auto luma=[&](unsigned x,unsigned y){const uint8_t* p=bgra+size_t(y)*pitch+size_t(x)*4;return (.0722f*p[0]+.7152f*p[1]+.2126f*p[2])/255.f;};
 constexpr float bar=.02f; // bars are black; a night sky usually is not that uniform
 auto rowDark=[&](unsigned y){for(unsigned x=0;x<w;++x)if(luma(x,y)>=bar)return false;return true;};
 auto columnDark=[&](unsigned x,unsigned y0,unsigned y1){for(unsigned y=y0;y<y1;++y)if(luma(x,y)>=bar)return false;return true;};
 unsigned top=0,bottom=h,left=0,right=w;
 while(top<h*3/10&&rowDark(top))++top;
 while(bottom>h-h*3/10&&bottom>top+1&&rowDark(bottom-1))--bottom;
 while(left<w*3/10&&columnDark(left,top,bottom))++left;
 while(right>w-w*3/10&&right>left+1&&columnDark(right-1,top,bottom))--right;
 std::array<unsigned,256> histogram{};unsigned count=0;
 for(unsigned y=top;y<bottom;++y)for(unsigned x=left;x<right;++x){++histogram[(std::min)(255,int(luma(x,y)*255.f+.5f))];++count;}
 if(!count)return 0;
 unsigned seen=0;for(int i=0;i<256;++i){seen+=histogram[i];if(seen*2>=count)return i/255.f;}
 return 1;
}

struct Controller {
 int mode=0;             // 0 off, 1 adaptive (dark scenes only), 2 always
 int lastMode=1;         // what the F5 toggle switches back on
 float strength=.6f;     // 0..1 of maxCurve
 float darkKey=.07f,brightKey=.24f; // full lift at or below darkKey, none at or above brightKey
 float blackKey=.012f;   // a black screen (fade, loading) is not a scene: hold the current lift
 double riseSeconds=.8,fallSeconds=.25; // eye-like adaptation; leave dark scenes faster than entering them
 float applied=0,key=-1;double last=-1;
 float darkness(float k)const{
  if(k<0)return 0;
  const float t=std::clamp((brightKey-k)/(brightKey-darkKey),0.f,1.f);return t*t*(3-2*t);
 }
 float wanted(float k)const{
  const float full=std::clamp(strength,0.f,1.f)*maxCurve;
  if(mode==2)return full;
  if(mode!=1)return 0;
  if(k<blackKey)return applied; // not measured yet, or a black screen
  return full*darkness(k);
 }
 // now: seconds; k: latest scene key, negative when none is known yet.
 void update(double now,float k){
  key=k;
  if(mode!=1){applied=wanted(k);last=now;return;}
  const float target=wanted(k);
  if(last<0){last=now;return;}
  const double dt=std::clamp(now-last,0.,.25);last=now;
  const double tau=target>applied?riseSeconds:fallSeconds;
  applied+=float((target-applied)*(1-std::exp(-dt/tau)));
 }
 void setMode(int m){m=std::clamp(m,0,2);if(m)lastMode=m;if(m==mode)return;mode=m;if(!m)applied=0;last=-1;}
 void toggle(){setMode(mode?0:lastMode);}
 bool lifting()const{return mode!=0&&applied>.005f;}
 void load(const std::filesystem::path& path){
  std::ifstream f(path);int m=0,l=1;float s=.6f;
  if(f>>m>>s){mode=std::clamp(m,0,2);strength=std::clamp(s,0.f,1.f);if(f>>l)lastMode=std::clamp(l,1,2);}
  if(mode)lastMode=mode;
 }
 void save(const std::filesystem::path& path)const{std::ofstream(path)<<mode<<' '<<strength<<' '<<lastMode<<'\n';}
};

} // namespace shadowlift

class ShadowLift {
 static constexpr unsigned thumbW=128,thumbH=72;
 struct Output {Texture image;ComPtr<ID3D11RenderTargetView> target;unsigned w=0,h=0;};
 struct Constants {float strength,width,height,pad;};
 ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> liftPs,thumbPs;ComPtr<ID3D11Buffer> constants;ComPtr<ID3D11SamplerState> sampler;
 Output outputs[2],thumb;ComPtr<ID3D11Texture2D> staging[3];unsigned head=0,pending=0;double lastMeasure=-1;
 void init(Graphics& g){
  if(vs)return;
  const char* code=R"(
cbuffer Settings:register(b0){float Strength;float ThumbW;float ThumbH;float Pad;};
Texture2D<float4> Source:register(t0);SamplerState Linear:register(s0);
struct V{float4 p:SV_POSITION;float2 uv:TEXCOORD0;};
V vertex(uint id:SV_VertexID){V o;float2 u=float2((id<<1)&2,id&2);o.p=float4(u*float2(2,-2)+float2(-1,1),0,1);o.uv=u;return o;}
float4 lift(V i):SV_TARGET{
 float3 c=Source.Load(int3(int2(i.p.xy),0)).rgb;
 float v=max(c.r,max(c.g,c.b));
 if(v<=0)return float4(c,1);
 float u=1-v,l=v+Strength*v*u*u*u*u;
 // Scale by the brightest channel: hue and saturation stay, nothing clips.
 float3 o=c*(l/v);
 // The steeper shadow slope widens 8-bit steps; a fixed sub-step dither hides them.
 float n=frac(52.9829189*frac(dot(i.p.xy,float2(.06711056,.00583715))))-.5;
 o+=n/255*saturate((l-v)*16);
 return float4(saturate(o),1);
}
float4 thumb(V i):SV_TARGET{
 float2 cell=1/float2(ThumbW,ThumbH),origin=i.uv-cell*.5;float3 sum=0;
 [unroll]for(int y=0;y<4;++y)[unroll]for(int x=0;x<4;++x)sum+=Source.SampleLevel(Linear,origin+cell*(float2(x,y)+.5)/4,0).rgb;
 return float4(sum/16,1);
}
)";
  auto compile=[&](const char* entry,const char* profile){ComPtr<ID3DBlob> blob,error;check(D3DCompile(code,strlen(code),nullptr,nullptr,nullptr,entry,profile,D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&blob,&error),"Shadow lift shader");return blob;};
  auto v=compile("vertex","vs_5_0"),l=compile("lift","ps_5_0"),t=compile("thumb","ps_5_0");
  check(g.device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&vs),"Shadow lift vertex shader");
  check(g.device->CreatePixelShader(l->GetBufferPointer(),l->GetBufferSize(),nullptr,&liftPs),"Shadow lift pixel shader");
  check(g.device->CreatePixelShader(t->GetBufferPointer(),t->GetBufferSize(),nullptr,&thumbPs),"Shadow lift thumbnail shader");
  D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(Constants);b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(g.device->CreateBuffer(&b,nullptr,&constants),"Shadow lift constants");
  D3D11_SAMPLER_DESC s{};s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;s.MaxLOD=D3D11_FLOAT32_MAX;check(g.device->CreateSamplerState(&s,&sampler),"Shadow lift sampler");
 }
 static void sourceSize(ID3D11ShaderResourceView* source,unsigned& w,unsigned& h){
  ComPtr<ID3D11Resource> resource;source->GetResource(&resource);ComPtr<ID3D11Texture2D> texture;check(resource.As(&texture),"Shadow lift source");
  D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);w=d.Width;h=d.Height;
 }
 void ensure(Graphics& g,Output& o,unsigned w,unsigned h){
  if(o.target&&o.w==w&&o.h==h)return;
  o.image.create(g.device.Get(),w,h);o.target.Reset();check(g.device->CreateRenderTargetView(o.image.texture.Get(),nullptr,&o.target),"Shadow lift target");o.w=w;o.h=h;
 }
 void draw(Graphics& g,ID3D11PixelShader* ps,ID3D11ShaderResourceView* source,Output& o){
  const Constants c{control.applied,float(thumbW),float(thumbH),0};g.context->UpdateSubresource(constants.Get(),0,nullptr,&c,0,0);
  g.context->OMSetRenderTargets(1,o.target.GetAddressOf(),nullptr);g.context->OMSetBlendState(nullptr,nullptr,~0u);g.context->OMSetDepthStencilState(nullptr,0);g.context->RSSetState(nullptr);
  D3D11_VIEWPORT viewport{0,0,float(o.w),float(o.h),0,1};g.context->RSSetViewports(1,&viewport);
  g.context->IASetInputLayout(nullptr);g.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  g.context->VSSetShader(vs.Get(),nullptr,0);g.context->PSSetShader(ps,nullptr,0);g.context->PSSetConstantBuffers(0,1,constants.GetAddressOf());g.context->PSSetSamplers(0,1,sampler.GetAddressOf());
  g.context->PSSetShaderResources(0,1,&source);g.context->Draw(3,0);
  ID3D11ShaderResourceView* empty=nullptr;g.context->PSSetShaderResources(0,1,&empty);g.context->OMSetRenderTargets(0,nullptr,nullptr);
 }
public:
 shadowlift::Controller control;
 double toastUntil=0;
 bool active()const{return control.mode!=0;}
 bool lifting()const{return control.lifting();}
 // Measures the original image (at most 20 times per second; read back a
 // few frames later without waiting for the GPU) and advances the adaptation.
 void measure(Graphics& g,ID3D11ShaderResourceView* source,double now){
  init(g);
  while(pending){
   D3D11_MAPPED_SUBRESOURCE m{};const HRESULT hr=g.context->Map(staging[head].Get(),0,D3D11_MAP_READ,pending==3?0:D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
   if(hr==DXGI_ERROR_WAS_STILL_DRAWING)break;
   if(SUCCEEDED(hr)){control.key=shadowlift::sceneKey(static_cast<const uint8_t*>(m.pData),thumbW,thumbH,m.RowPitch);g.context->Unmap(staging[head].Get(),0);}
   head=(head+1)%3;--pending;
  }
  if(control.mode==1&&source&&pending<3&&(lastMeasure<0||now-lastMeasure>=.05)){
   ensure(g,thumb,thumbW,thumbH);
   const unsigned slot=(head+pending)%3;
   if(!staging[slot]){D3D11_TEXTURE2D_DESC d{};thumb.image.texture->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;check(g.device->CreateTexture2D(&d,nullptr,&staging[slot]),"Shadow lift readback");}
   draw(g,thumbPs.Get(),source,thumb);g.context->CopyResource(staging[slot].Get(),thumb.image.texture.Get());++pending;lastMeasure=now;
  }
  control.update(now,control.key);
 }
 // The lifted copy of one image; slot 0 is the base image, slot 1 the NR result.
 ID3D11ShaderResourceView* apply(Graphics& g,ID3D11ShaderResourceView* source,int slot){
  if(!source||!lifting())return source;
  init(g);unsigned w=0,h=0;sourceSize(source,w,h);if(!w||!h)return source;
  auto& o=outputs[std::clamp(slot,0,1)];ensure(g,o,w,h);draw(g,liftPs.Get(),source,o);return o.image.view.Get();
 }
 void reset(){control.key=-1;control.last=-1;lastMeasure=-1;}
 std::string status(bool czech)const{
  if(!control.mode)return czech?"Zesvětlení vypnuto":"Shadow lift off";
  char text[96];const int lift=int(control.applied/shadowlift::maxCurve*100+.5f);
  if(control.mode==2)std::snprintf(text,sizeof(text),czech?"Zesvětlení stále %d %%":"Shadow lift always %d%%",lift);
  else if(control.key<0)std::snprintf(text,sizeof(text),czech?"Zesvětlení adaptivní, měří…":"Shadow lift adaptive, measuring…");
  else std::snprintf(text,sizeof(text),czech?"Jas scény %d %% | zesvětlení %d %%":"Scene %d%% | lift %d%%",int(control.key*100+.5f),lift);
  return text;
 }
};
