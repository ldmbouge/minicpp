#import <Metal/Metal.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <random>
#include <thread>
#include <atomic>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static void spin(double usec){auto s=clk::now(); volatile double x=0; while(us(s,clk::now())<usec) x=x+1;}
struct Params{int n,c,nbChanged,nbLoads;}; struct Act{int est,lst,p,h;};
static const char* warmSrc="#include <metal_stdlib>\nusing namespace metal;\nkernel void w(device float* a [[buffer(0)]], uint i [[thread_position_in_grid]]){ float x=a[i%64]; for(int k=0;k<20000;k++) x=fma(x,1.0001f,0.5f); if(x==12345.f) a[0]=x; }";
int main(int argc,char**argv){ @autoreleasepool{
  std::ifstream f(argv[1]); std::stringstream ss; ss<<f.rdbuf();
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:ss.str().c_str()] options:nil error:&e]; if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLComputePipelineState> ps0=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"energeticReasoning"] error:&e];
  id<MTLComputePipelineState> ps1=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"energeticReasoningSimd"] error:&e];
  id<MTLComputePipelineState> ps=ps0; int mult=1;
  id<MTLLibrary> wl=[d newLibraryWithSource:[NSString stringWithUTF8String:warmSrc] options:nil error:&e];
  id<MTLComputePipelineState> wps=[d newComputePipelineStateWithFunction:[wl newFunctionWithName:@"w"] error:&e];
  int n=120, nl=52, c=12; std::mt19937 rng(1);
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> bp=[d newBufferWithLength:sizeof(Params) options:o], ba=[d newBufferWithLength:n*sizeof(Act) options:o], bl=[d newBufferWithLength:n*sizeof(Act) options:o],
     bmin=[d newBufferWithLength:n*4 options:o], bmax=[d newBufferWithLength:n*4 options:o], bf=[d newBufferWithLength:4 options:o];
  Act* A=(Act*)ba.contents; Act* L=(Act*)bl.contents;
  for(int i=0;i<n;i++){int est=rng()%400, p=1+rng()%10; A[i]={est, est+(int)(rng()%60), p, (int)(rng()%5)};}
  for(int k=0;k<nl;k++){ L[k]=A[k]; L[k].h=1+rng()%5; A[k].h=L[k].h; }
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> ev=[d newSharedEvent]; uint64_t val=0;
  auto launch=[&](int nbChanged)->std::pair<double,double>{
    *(Params*)bp.contents={n,c,nbChanged,nl}; *(int*)bf.contents=0;
    for(int k=0;k<nl;k++){((int*)bmin.contents)[k]=L[k].est; ((int*)bmax.contents)[k]=L[k].lst;}
    long un=n-nbChanged, pairs=(long)n*n-un*un;
    auto s=clk::now();
    id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
    [en setComputePipelineState:ps]; id<MTLBuffer> bs[6]={bp,ba,bl,bmin,bmax,bf}; for(int i=0;i<6;i++)[en setBuffer:bs[i] offset:0 atIndex:i];
    [en dispatchThreads:MTLSizeMake(pairs*mult,1,1) threadsPerThreadgroup:MTLSizeMake(ps.threadExecutionWidth,1,1)]; [en endEncoding];
    val++; [cb encodeSignalEvent:ev value:val]; [cb commit]; while(ev.signaledValue<val){}
    double wall=us(s,clk::now()); [cb waitUntilCompleted]; return {wall,(cb.GPUEndTime-cb.GPUStartTime)*1e6};
  };
  auto bench=[&](const char* name,int nbChanged,double gap){
    std::vector<double> w,g; for(int it=0;it<1000;it++){ spin(gap); auto r=launch(nbChanged); w.push_back(r.first); g.push_back(r.second);} 
    std::sort(w.begin(),w.end()); std::sort(g.begin(),g.end());
    printf("  %-28s changed %3d: GPU exec median %6.1fus | wall median %6.1fus\n", name, nbChanged, g[500], w[500]);
  };
  for(int ch: {1,10,120}){ ps=ps0; mult=1; launch(ch); std::vector<int> a0((int*)bmin.contents,(int*)bmin.contents+nl), b0((int*)bmax.contents,(int*)bmax.contents+nl); int f0=*(int*)bf.contents;
     ps=ps1; mult=32; launch(ch); bool same = f0==*(int*)bf.contents && std::equal(a0.begin(),a0.end(),(int*)bmin.contents) && std::equal(b0.begin(),b0.end(),(int*)bmax.contents);
     int filt=0; for(int k=0;k<nl;k++) filt += a0[k]!=L[k].est || b0[k]!=L[k].lst; printf("  changed %3d: same result %s (fail=%d, %d loads filtered)\n", ch, same?"yes":"NO", f0, filt); }
  for(const char* kn: {"pair/thread","SIMD/pair"}){ bool s=kn[0]=='S'; ps=s?ps1:ps0; mult=s?32:1; printf(" %s\n",kn);
  for(int ch: {1,10,120}) bench("cold (20us CPU gap)", ch, 20);
  }
  // keep the GPU busy from another queue
  std::atomic<bool> stop{false}; id<MTLCommandQueue> wq=[d newCommandQueue]; id<MTLBuffer> wb=[d newBufferWithLength:256 options:o];
  std::thread warm([&]{ while(!stop){ @autoreleasepool{ id<MTLCommandBuffer> cb=[wq commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
     [en setComputePipelineState:wps]; [en setBuffer:wb offset:0 atIndex:0]; [en dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; [cb commit]; [cb waitUntilCompleted]; } } });
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  for(const char* kn: {"pair/thread","SIMD/pair"}){ bool s=kn[0]=='S'; ps=s?ps1:ps0; mult=s?32:1; printf(" %s\n",kn);
  for(int ch: {1,10,120}) bench("GPU kept warm (other queue)", ch, 20); }
  stop=true; warm.join();
}}
