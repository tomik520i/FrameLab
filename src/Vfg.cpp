// Public NVIDIA VFX/CUDA C APIs, loaded dynamically. Integration informed by
// NVIDIA-Maxine/VFX-SDK-Samples (MIT) and Veyra VfgBackend (GPL-3.0).
#include "Vfg.hpp"
#include "VfgPairBinding.hpp"
#include <cuda.h>
#include <cudaD3D11.h>
#include <vector>
#include <fstream>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
static double vfgClockMs(){LARGE_INTEGER c,f;QueryPerformanceCounter(&c);QueryPerformanceFrequency(&f);return double(c.QuadPart)*1000/double(f.QuadPart);}
struct Vfg::Impl {
 HMODULE driver=nullptr;std::vector<HMODULE> dlls;DLL_DIRECTORY_COOKIE directory=nullptr;
 CUcontext ctx=nullptr;CUdevice gpu=0;CUstream stream=nullptr;CUevent first=nullptr,last=nullptr;
 CUgraphicsResource resource=nullptr;CUdeviceptr inputs[2]{},output=0;void* images[3]{};void* effect=nullptr;
 CUgraphicsResource inputResources[2]{};ComPtr<ID3D11Texture2D> inputTextures[2];
 unsigned w=0,h=0,multiplier=2;bool pending=false;float ms=0;Vfg::GenerateTiming timing;
 // Worker for NvVFX_Run. stage: 0 idle, 1 running on the worker, 2 run returned, 3 output copy queued.
 bool threaded=false;std::thread worker;std::mutex jobMutex;std::condition_variable jobSignal;bool jobQueued=false,stopWorker=false;
 std::atomic<int> stage{0};std::atomic<float> workerRunMs{0};std::string workerError;
 void startWorker(){threaded=true;worker=std::thread([this]{
  cuCtxSetCurrentFn(ctx);
  for(;;){
   {std::unique_lock lock(jobMutex);jobSignal.wait(lock,[&]{return stopWorker||jobQueued;});if(stopWorker)return;jobQueued=false;}
   std::string error;const double started=vfgClockMs();
   try{cu(cuEventRecordFn(first,stream),"Start GPU timer");cv(run(effect,1),"Run VFG");}catch(const std::exception& e){error=e.what();}
   workerRunMs.store(float(vfgClockMs()-started));{std::lock_guard lock(jobMutex);workerError=error;}stage.store(2,std::memory_order_release);
  }
 });}
 void stopWorkerThread(){{std::lock_guard lock(jobMutex);stopWorker=true;}jobSignal.notify_all();if(worker.joinable())worker.join();}
 void queueOutputCopy(){
  cu(cuGraphicsMapResourcesFn(1,&resource,stream),"Map output");
  CUarray array=nullptr;
  try{
   cu(cuGraphicsSubResourceGetMappedArrayFn(&array,resource,0,0),"Output array");
   CUDA_MEMCPY2D copy{};copy.srcMemoryType=CU_MEMORYTYPE_DEVICE;copy.srcDevice=output;copy.srcPitch=w*4;copy.dstMemoryType=CU_MEMORYTYPE_ARRAY;copy.dstArray=array;copy.WidthInBytes=w*4;copy.Height=h;
   cu(cuMemcpy2DAsyncFn(&copy,stream),"GPU output copy");
  }catch(...){cuGraphicsUnmapResourcesFn(1,&resource,stream);throw;}
  cu(cuGraphicsUnmapResourcesFn(1,&resource,stream),"Unmap output");cu(cuEventRecordFn(last,stream),"End GPU timer");
 }
 std::uint64_t uploadRevision=0;VfgPairBinding pairBinding;
#define FN(n) decltype(&n) n##Fn=nullptr
 FN(cuDeviceGetAttribute);FN(cuInit);FN(cuD3D11GetDevice);FN(cuDevicePrimaryCtxRetain);FN(cuDevicePrimaryCtxRelease);FN(cuCtxSetCurrent);
 FN(cuStreamCreate);FN(cuStreamDestroy);FN(cuStreamSynchronize);FN(cuMemAlloc);FN(cuMemFree);FN(cuMemcpyHtoD);
 FN(cuGraphicsD3D11RegisterResource);FN(cuGraphicsUnregisterResource);FN(cuGraphicsMapResources);FN(cuGraphicsUnmapResources);FN(cuGraphicsSubResourceGetMappedArray);
 FN(cuMemcpy2DAsync);FN(cuEventCreate);FN(cuEventDestroy);FN(cuEventRecord);FN(cuEventQuery);FN(cuEventElapsedTime);
#undef FN
 int(__cdecl* create)(const char*,void**)=nullptr;void(__cdecl* destroy)(void*)=nullptr;
 int(__cdecl* setU32)(void*,const char*,unsigned)=nullptr;int(__cdecl* setImage)(void*,const char*,void*)=nullptr;
 int(__cdecl* setStream)(void*,const char*,CUstream)=nullptr;int(__cdecl* load)(void*)=nullptr;int(__cdecl* run)(void*,int)=nullptr;
 int(__cdecl* imageCreate)(unsigned,unsigned,int,int,unsigned,unsigned,unsigned,void**)=nullptr;
 void(__cdecl* imageDealloc)(void*)=nullptr;void(__cdecl* imageDestroy)(void*)=nullptr;
 int(__cdecl* imageInit)(void*,unsigned,unsigned,int,void*,int,int,unsigned,unsigned)=nullptr;
 int(__cdecl* fromD3D)(DXGI_FORMAT,int*,int*,unsigned char*)=nullptr;
 void cu(CUresult r,const char* s){if(r!=CUDA_SUCCESS)throw std::runtime_error(std::string(s)+" CUDA="+std::to_string(r));}
 void cv(int r,const char* s){if(r)throw std::runtime_error(std::string(s)+" VFX="+std::to_string(r));}
 template<class T> void bind(HMODULE m,const char* name,T& out){out=reinterpret_cast<T>(GetProcAddress(m,name));if(!out)throw std::runtime_error(std::string("Missing API: ")+name);}
 ~Impl(){
  stopWorkerThread();
  if(ctx&&cuCtxSetCurrentFn)cuCtxSetCurrentFn(ctx);if(stream&&cuStreamSynchronizeFn)cuStreamSynchronizeFn(stream);
  if(effect&&destroy)destroy(effect);for(auto i:images)if(i&&imageDestroy)imageDestroy(i);
  if(resource&&cuGraphicsUnregisterResourceFn)cuGraphicsUnregisterResourceFn(resource);
  for(auto r:inputResources)if(r&&cuGraphicsUnregisterResourceFn)cuGraphicsUnregisterResourceFn(r);
  for(auto a:inputs)if(a&&cuMemFreeFn)cuMemFreeFn(a);if(output&&cuMemFreeFn)cuMemFreeFn(output);
  if(first&&cuEventDestroyFn)cuEventDestroyFn(first);if(last&&cuEventDestroyFn)cuEventDestroyFn(last);
  if(stream&&cuStreamDestroyFn)cuStreamDestroyFn(stream);if(ctx&&cuDevicePrimaryCtxReleaseFn)cuDevicePrimaryCtxReleaseFn(gpu);
  for(auto it=dlls.rbegin();it!=dlls.rend();++it)FreeLibrary(*it);if(directory)RemoveDllDirectory(directory);if(driver)FreeLibrary(driver);
 }
};
Vfg::Vfg()=default;Vfg::~Vfg()=default;void Vfg::reset(){p.reset();}
int Vfg::cudaArchitecture(ID3D11Device* device){
 ComPtr<IDXGIDevice> gd;ComPtr<IDXGIAdapter> adapter;DXGI_ADAPTER_DESC desc{};
 if(FAILED(device->QueryInterface(IID_PPV_ARGS(&gd)))||FAILED(gd->GetAdapter(&adapter))||FAILED(adapter->GetDesc(&desc))||desc.VendorId!=0x10de)return false;
 HMODULE driver=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!driver)return false;
 auto init=reinterpret_cast<CUresult(CUDAAPI*)(unsigned)>(GetProcAddress(driver,"cuInit"));
 auto get=reinterpret_cast<CUresult(CUDAAPI*)(CUdevice*,IDXGIAdapter*)>(GetProcAddress(driver,"cuD3D11GetDevice"));
 auto attribute=reinterpret_cast<CUresult(CUDAAPI*)(int*,CUdevice_attribute,CUdevice)>(GetProcAddress(driver,"cuDeviceGetAttribute"));
 CUdevice gpu=0;int major=0,minor=0;bool known=init&&get&&attribute&&init(0)==CUDA_SUCCESS&&get(&gpu,adapter.Get())==CUDA_SUCCESS&&attribute(&major,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR,gpu)==CUDA_SUCCESS&&attribute(&minor,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR,gpu)==CUDA_SUCCESS;
 FreeLibrary(driver);return known?major*10+minor:0;
}
bool Vfg::supportedAdapter(ID3D11Device* device){auto sm=cudaArchitecture(device);return sm==89||sm/10==12;}
void Vfg::initialize(ID3D11Device* device,ID3D11Texture2D* texture,unsigned w,unsigned h,unsigned mode,const std::filesystem::path& runtime,bool automaticCuts){
 reset();auto q=std::make_unique<Impl>();auto& a=*q;a.w=w;a.h=h;
 a.driver=LoadLibraryExW(L"nvcuda.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);if(!a.driver)throw std::runtime_error("CUDA driver DLL missing");
#define B(n,s) a.bind(a.driver,s,a.n##Fn)
 B(cuInit,"cuInit");B(cuD3D11GetDevice,"cuD3D11GetDevice");B(cuDevicePrimaryCtxRetain,"cuDevicePrimaryCtxRetain");B(cuDevicePrimaryCtxRelease,"cuDevicePrimaryCtxRelease_v2");B(cuCtxSetCurrent,"cuCtxSetCurrent");
 B(cuStreamCreate,"cuStreamCreate");B(cuStreamDestroy,"cuStreamDestroy_v2");B(cuStreamSynchronize,"cuStreamSynchronize");B(cuMemAlloc,"cuMemAlloc_v2");B(cuMemFree,"cuMemFree_v2");B(cuMemcpyHtoD,"cuMemcpyHtoD_v2");
 B(cuGraphicsD3D11RegisterResource,"cuGraphicsD3D11RegisterResource");B(cuGraphicsUnregisterResource,"cuGraphicsUnregisterResource");B(cuGraphicsMapResources,"cuGraphicsMapResources");B(cuGraphicsUnmapResources,"cuGraphicsUnmapResources");B(cuGraphicsSubResourceGetMappedArray,"cuGraphicsSubResourceGetMappedArray");
 B(cuMemcpy2DAsync,"cuMemcpy2DAsync_v2");B(cuEventCreate,"cuEventCreate");B(cuEventDestroy,"cuEventDestroy_v2");B(cuEventRecord,"cuEventRecord");B(cuEventQuery,"cuEventQuery");B(cuEventElapsedTime,"cuEventElapsedTime");
#undef B
 a.cu(a.cuInitFn(0),"Init");ComPtr<IDXGIDevice> gd;check(device->QueryInterface(IID_PPV_ARGS(&gd)),"DXGI device");ComPtr<IDXGIAdapter> adapter;gd->GetAdapter(&adapter);
 a.cu(a.cuD3D11GetDeviceFn(&a.gpu,adapter.Get()),"D3D CUDA adapter");a.bind(a.driver,"cuDeviceGetAttribute",a.cuDeviceGetAttributeFn);int major=0,minor=0;
 a.cu(a.cuDeviceGetAttributeFn(&major,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR,a.gpu),"GPU architecture");a.cu(a.cuDeviceGetAttributeFn(&minor,CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR,a.gpu),"GPU architecture");
 if(!((major==8&&minor==9)||major==12))throw std::runtime_error("NVIDIA VFG requires Ada/Blackwell (RTX 40/50). Select D3D11 Optical Flow for older GPUs.");
 a.cu(a.cuDevicePrimaryCtxRetainFn(&a.ctx,a.gpu),"Context");a.cu(a.cuCtxSetCurrentFn(a.ctx),"Current context");
 a.cu(a.cuStreamCreateFn(&a.stream,CU_STREAM_NON_BLOCKING),"Stream");a.cu(a.cuEventCreateFn(&a.first,0),"Event");a.cu(a.cuEventCreateFn(&a.last,0),"Event");
 const auto folder=std::filesystem::absolute(runtime);a.directory=AddDllDirectory(folder.c_str());HMODULE core=nullptr,image=nullptr;
 for(const auto name:{L"cudart64_12.dll",L"NVCVImage.dll",L"nvngxruntime.dll",L"NVVideoEffects.dll",L"nvVFXVideoFrameGeneration.dll"}){
  auto path=folder/name;auto m=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32|LOAD_LIBRARY_SEARCH_USER_DIRS);
  if(!m)throw std::runtime_error("Cannot load "+path.string()+" error="+std::to_string(GetLastError()));a.dlls.push_back(m);
  if(std::wstring(name)==L"NVCVImage.dll")image=m;if(std::wstring(name)==L"NVVideoEffects.dll")core=m;
 }
#define V(n,s) a.bind(core,s,a.n)
 V(create,"NvVFX_CreateEffect");V(destroy,"NvVFX_DestroyEffect");V(setU32,"NvVFX_SetU32");V(setImage,"NvVFX_SetImage");V(setStream,"NvVFX_SetCudaStream");V(load,"NvVFX_Load");V(run,"NvVFX_Run");
#undef V
#define I(n,s) a.bind(image,s,a.n)
 I(imageCreate,"NvCVImage_Create");I(imageDealloc,"NvCVImage_Dealloc");I(imageDestroy,"NvCVImage_Destroy");I(imageInit,"NvCVImage_Init");I(fromD3D,"NvCVImage_FromD3DFormat");
#undef I
 int pixel=0,type=0;unsigned char layout=0;a.cv(a.fromD3D(DXGI_FORMAT_B8G8R8A8_UNORM,&pixel,&type,&layout),"Image format");
 for(int i=0;i<3;++i){CUdeviceptr& mem=i<2?a.inputs[i]:a.output;a.cu(a.cuMemAllocFn(&mem,size_t(w)*h*4),"Allocate GPU pixels");
  a.cv(a.imageCreate(1,1,pixel,type,layout,0,1,&a.images[i]),"Image descriptor");a.imageDealloc(a.images[i]);a.cv(a.imageInit(a.images[i],w,h,w*4,reinterpret_cast<void*>(mem),pixel,type,layout,1),"Bind GPU image");}
 a.cu(a.cuGraphicsD3D11RegisterResourceFn(&a.resource,texture,0),"CUDA D3D11 output");
 a.cv(a.create("VideoFrameGeneration",&a.effect),"Create VFG");a.cv(a.setStream(a.effect,"CudaStream",a.stream),"VFG stream");
 a.cv(a.setU32(a.effect,"InputWidth",w),"Width");a.cv(a.setU32(a.effect,"InputHeight",h),"Height");a.cv(a.setU32(a.effect,"Mode",mode),"Quality");
 a.cv(a.setU32(a.effect,"AutomaticShotChangeDetectionEnabled",automaticCuts?1:0),"Cut detection");
 a.cv(a.setImage(a.effect,"SrcImage0",a.images[0]),"Input A");a.cv(a.setImage(a.effect,"SrcImage1",a.images[1]),"Input B");
 a.cv(a.load(a.effect),"Load VFG model");a.cv(a.setImage(a.effect,"DstImage0",a.images[2]),"Output");a.cv(a.setU32(a.effect,"FrameMultiplier",2),"2x mode");if(threadedRun)a.startWorker();p=std::move(q);
}
void Vfg::upload(const unsigned char* pixels,unsigned i){auto& a=*p;if(i>1||a.pending)throw std::runtime_error("Invalid or busy VFG upload");a.cu(a.cuMemcpyHtoDFn(a.inputs[i],pixels,size_t(a.w)*a.h*4),"Upload CUDA input");++a.uploadRevision;}
void Vfg::upload(ID3D11Texture2D* texture,unsigned i){auto& a=*p;
 if(i>1||a.pending)throw std::runtime_error("Invalid or busy VFG texture upload");
 D3D11_TEXTURE2D_DESC d{};texture->GetDesc(&d);
 if(d.Width!=a.w||d.Height!=a.h||d.Format!=DXGI_FORMAT_B8G8R8A8_UNORM)throw std::runtime_error("VFG texture dimensions/format mismatch");
 a.cu(a.cuCtxSetCurrentFn(a.ctx),"Texture upload context");
 const bool sharedWithOther=a.inputTextures[1-i].Get()==texture;
 if(!sharedWithOther&&a.inputTextures[i].Get()!=texture){
  a.cu(a.cuStreamSynchronizeFn(a.stream),"Retire input transfer");
  if(a.inputResources[i])a.cu(a.cuGraphicsUnregisterResourceFn(a.inputResources[i]),"Unregister input");
  a.inputResources[i]=nullptr;a.inputTextures[i]=texture;
  a.cu(a.cuGraphicsD3D11RegisterResourceFn(&a.inputResources[i],texture,0),"CUDA D3D11 input");
 }
 auto resource=a.inputResources[sharedWithOther?1-i:i];a.cu(a.cuGraphicsMapResourcesFn(1,&resource,a.stream),"Map input");
 CUarray array=nullptr;
 try{
  a.cu(a.cuGraphicsSubResourceGetMappedArrayFn(&array,resource,0,0),"Input array");
  CUDA_MEMCPY2D copy{};copy.srcMemoryType=CU_MEMORYTYPE_ARRAY;copy.srcArray=array;copy.dstMemoryType=CU_MEMORYTYPE_DEVICE;copy.dstDevice=a.inputs[i];copy.dstPitch=a.w*4;copy.WidthInBytes=a.w*4;copy.Height=a.h;
  a.cu(a.cuMemcpy2DAsyncFn(&copy,a.stream),"GPU input copy");
 }catch(...){a.cuGraphicsUnmapResourcesFn(1,&resource,a.stream);throw;}
 a.cu(a.cuGraphicsUnmapResourcesFn(1,&resource,a.stream),"Unmap input");++a.uploadRevision;
}
void Vfg::generate(unsigned current,bool cut,unsigned index,unsigned multiplier){auto& a=*p;
 if(current>1||a.pending||multiplier<2||multiplier>4||index<1||index>=multiplier)throw std::runtime_error("Invalid or busy VFG temporal position");
 if(a.multiplier!=multiplier){a.cv(a.setU32(a.effect,"FrameMultiplier",multiplier),"Frame multiplier");a.multiplier=multiplier;}
 bool newPair=a.pairBinding.needs(a.uploadRevision,current,cut,multiplier,index);
#ifdef FRAMELAB_VFG_REBIND_EACH_OUTPUT
 newPair=true; // Offline benchmark baseline only; reproduces preview.6 integration.
#endif
 if(newPair){
  a.cv(a.setImage(a.effect,"SrcImage0",a.images[1-current]),"Previous");a.cv(a.setImage(a.effect,"SrcImage1",a.images[current]),"Current");
  a.cv(a.setU32(a.effect,"ShotChange",cut?1:0),"Cut");a.pairBinding.bound(a.uploadRevision,current,cut,multiplier);
 }
 a.cv(a.setU32(a.effect,"FrameIndex",index),"Temporal position");
 if(a.threaded){a.timing={};a.pending=true;a.stage.store(1);{std::lock_guard lock(a.jobMutex);a.jobQueued=true;}a.jobSignal.notify_one();return;}
 auto clock=vfgClockMs;const double t0=clock();
 a.cu(a.cuGraphicsMapResourcesFn(1,&a.resource,a.stream),"Map output");const double t1=clock();
 a.cu(a.cuEventRecordFn(a.first,a.stream),"Start GPU timer");a.cv(a.run(a.effect,1),"Run VFG");const double t2=clock();
 CUarray array=nullptr;a.cu(a.cuGraphicsSubResourceGetMappedArrayFn(&array,a.resource,0,0),"Output array");
 CUDA_MEMCPY2D copy{};copy.srcMemoryType=CU_MEMORYTYPE_DEVICE;copy.srcDevice=a.output;copy.srcPitch=a.w*4;copy.dstMemoryType=CU_MEMORYTYPE_ARRAY;copy.dstArray=array;copy.WidthInBytes=a.w*4;copy.Height=a.h;
 a.cu(a.cuMemcpy2DAsyncFn(&copy,a.stream),"GPU output copy");a.cu(a.cuGraphicsUnmapResourcesFn(1,&a.resource,a.stream),"Unmap output");a.cu(a.cuEventRecordFn(a.last,a.stream),"End GPU timer");a.pending=true;
 a.timing={float(t1-t0),float(t2-t1),float(clock()-t2)};
}
bool Vfg::ready(){if(!p||!p->pending)return false;auto& a=*p;
 if(a.threaded){
  const int stage=a.stage.load(std::memory_order_acquire);if(stage==1)return false;
  if(stage==2){
   std::string error;{std::lock_guard lock(a.jobMutex);error=a.workerError;}
   if(!error.empty()){a.pending=false;a.stage.store(0);throw std::runtime_error(error);}
   const double started=vfgClockMs();a.cu(a.cuCtxSetCurrentFn(a.ctx),"VFG output context");a.queueOutputCopy();
   a.timing={0,a.workerRunMs.load(),float(vfgClockMs()-started)};a.stage.store(3);
  }
 }
 auto result=a.cuEventQueryFn(a.last);if(result==CUDA_ERROR_NOT_READY)return false;a.cu(result,"GPU completion");a.cu(a.cuEventElapsedTimeFn(&a.ms,a.first,a.last),"GPU elapsed");a.pending=false;a.stage.store(0);return true;}
float Vfg::gpuMs()const{return p?p->ms:0;}
Vfg::GenerateTiming Vfg::lastTiming()const{return p?p->timing:GenerateTiming{};}
