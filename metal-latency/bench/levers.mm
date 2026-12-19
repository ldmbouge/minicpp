#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <random>
#include <vector>
#include <algorithm>
#include <unistd.h>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static void spin(double usec){auto s=clk::now(); while(us(s,clk::now())<usec){}}
struct Params{int n,c,nbChanged,nbLoads;}; struct Act{int est,lst,p,h;};
int main(int argc,char**argv){ @autoreleasepool{
  const char* mode=argv[2]; long arg = argc>3? atol(argv[3]) : 0;
  std::ifstream f(argv[1]); std::stringstream ss; ss<<f.rdbuf();
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:ss.str().c_str()] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"energeticReasoning"] error:&e];
  int n=120, nl=52, c=12; std::mt19937 rng(1);
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> bp=[d newBufferWithLength:sizeof(Params) options:o], ba=[d newBufferWithLength:n*sizeof(Act) options:o], bl=[d newBufferWithLength:n*sizeof(Act) options:o],
     bmin=[d newBufferWithLength:n*4 options:o], bmax=[d newBufferWithLength:n*4 options:o], bf=[d newBufferWithLength:4 options:o];
  Act* A=(Act*)ba.contents; Act* L=(Act*)bl.contents;
  for(int i=0;i<n;i++){int est=rng()%400, p=1+rng()%10; A[i]={est, est+(int)(rng()%60), p, (int)(rng()%5)};}
  for(int k=0;k<nl;k++){ L[k]=A[k]; L[k].h=1+rng()%5; A[k].h=L[k].h; }
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> ev=[d newSharedEvent]; uint64_t val=0;
  id assertion=nil; BOOL ok=YES;
  if(!strcmp(mode,"consistent")) ok=((BOOL(*)(id,SEL,int))objc_msgSend)(d, sel_registerName("enableConsistentPerfState:"), (int)arg);
  if(!strcmp(mode,"assert")){ NSError* err=nil; assertion=((id(*)(id,SEL,long,NSError**))objc_msgSend)(d, sel_registerName("newPerformanceStateAssertion:error:"), arg, &err); ok = assertion!=nil; if(err) printf("assertion error: %s\n", err.localizedDescription.UTF8String); }
  if(!strcmp(mode,"priority")) ok=((BOOL(*)(id,SEL,unsigned long))objc_msgSend)(q, sel_registerName("setGPUPriority:"), (unsigned long)arg);
  bool wake = !strcmp(mode,"wake");
  printf("mode=%s arg=%ld -> call returned %d; currentPerformanceState=%ld, queue priority=%lu\n", mode, arg, ok,
     ((long(*)(id,SEL))objc_msgSend)(d, sel_registerName("currentPerformanceState")), ((unsigned long(*)(id,SEL))objc_msgSend)(q, sel_registerName("getGPUPriority")));
  std::vector<double> w,g; int nbChanged=1; long un=n-nbChanged, pairs=(long)n*n-un*un;
  for(int it=0; it<1500; it++){ @autoreleasepool{ spin(20);
    *(Params*)bp.contents={n,c,nbChanged,nl}; *(int*)bf.contents=0;
    auto s=clk::now();
    id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
    [en setComputePipelineState:ps]; id<MTLBuffer> bs[6]={bp,ba,bl,bmin,bmax,bf}; for(int i=0;i<6;i++)[en setBuffer:bs[i] offset:0 atIndex:i];
    [en dispatchThreads:MTLSizeMake(pairs,1,1) threadsPerThreadgroup:MTLSizeMake(ps.threadExecutionWidth,1,1)]; [en endEncoding];
    val++; [cb encodeSignalEvent:ev value:val];
    if(wake) ((void(*)(id,SEL,id,BOOL))objc_msgSend)(q, sel_registerName("commitCommandBuffer:wake:"), cb, (BOOL)arg); else [cb commit];
    { auto t=clk::now(); while(ev.signaledValue<val){ if(us(t,clk::now())>2e6){ printf("   launch never completed (event not signaled after 2s); status=%ld\n", (long)cb.status); fflush(stdout); _exit(0);} } } w.push_back(us(s,clk::now())); [cb waitUntilCompleted]; g.push_back((cb.GPUEndTime-cb.GPUStartTime)*1e6); } }
  std::sort(w.begin(),w.end()); std::sort(g.begin(),g.end());
  printf("   ER kernel, 240 pairs, single launches: GPU exec median %6.1fus | launch->seen median %6.1fus p10 %6.1f\n", g[750], w[750], w[150]);
  if(!strcmp(mode,"consistent")) printf("   disable consistent perf state -> %d\n", ((BOOL(*)(id,SEL))objc_msgSend)(d, sel_registerName("disableConsistentPerfState")));
  if(assertion) ((void(*)(id,SEL,id))objc_msgSend)(d, sel_registerName("removePerformanceStateAssertion:"), assertion);
}}
