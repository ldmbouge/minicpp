// Persistent kernel mailbox with the hidden system memory scope (__METAL_MEMORY_SCOPE_SYSTEM__), which MSL's
// thread_scope enum omits but the builtins accept: a system-scope fence compiles to the device fence's
// instruction with one more bit (0704 5484 0e00 vs 0a00).
// env SYS_OPT=<hex>: extra (hidden) MTLResourceOptions bits on the mailbox buffer (decoded in
//   -[IOGPUMetalResource initWithDevice:options:args:argsSize:]: bits 17, 18, 19, 24).
// usage: sysscope V   V 0: device scope (as persist3), 1: system fence, 2: system atomics, 3: both, 4: both + all memory flags
// m[0] CPU->GPU value, m[1] GPU echo, m[2] stop, m[4] GPU heartbeat
#import <Metal/Metal.h>
#import <objc/message.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
#if V == 2 || V == 3 || V == 4
#define SC __METAL_MEMORY_SCOPE_SYSTEM__
#else
#define SC __METAL_MEMORY_SCOPE_DEVICE__
#endif
#if V == 1 || V == 3 || V == 4
#define FSC __METAL_MEMORY_SCOPE_SYSTEM__
#else
#define FSC __METAL_MEMORY_SCOPE_DEVICE__
#endif
#if V == 4
#define FFL __METAL_MEMORY_FLAGS_ALL__
#else
#define FFL __METAL_MEMORY_FLAGS_DEVICE__
#endif
#define LD(p) __metal_atomic_load_explicit((device uint*)(p), int(memory_order_relaxed), SC, __METAL_MEMORY_FLAGS_NONE__)
#define ST(p, x) __metal_atomic_store_explicit((device uint*)(p), (x), int(memory_order_relaxed), SC, __METAL_MEMORY_FLAGS_NONE__)
kernel void k(device atomic_uint* m [[buffer(0)]], uint tid [[thread_position_in_grid]]) {
  if (tid != 0) return;
  uint last = 0;
  for (uint it = 1; it < 2000000000u; it++) {
    uint s = LD(&m[0]);
    if (s != last) { ST(&m[1], s); last = s; }
    ST(&m[4], it);
    __metal_atomic_fence(FFL, int(memory_order_seq_cst), FSC);
    if (LD(&m[2])) return;
  }
})";
int main(int argc,char**argv){ @autoreleasepool{
  setvbuf(stdout,nullptr,_IONBF,0); int v=atoi(argv[1]);
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue]; NSError* e=nil;
  MTLCompileOptions* co=[MTLCompileOptions new]; co.preprocessorMacros=@{@"V":@(v)};
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:co error:&e]; if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  MTLComputePipelineDescriptor* pd=[MTLComputePipelineDescriptor new]; pd.computeFunction=[lib newFunctionWithName:@"k"]; pd.forwardProgressUsage=MTLForwardProgressUsageWeak;
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e]; if(!ps){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  unsigned long xo=getenv("SYS_OPT")?strtoul(getenv("SYS_OPT"),nullptr,16):0;
  id<MTLBuffer> buf=[d newBufferWithLength:(16<<20) options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked|xo];
  if(!buf){ printf("buffer refused with extra options 0x%lx\n",xo); return 1; } printf("opts 0x%lx (unfiltered 0x%lx) ",xo,((unsigned long(*)(id,SEL))objc_msgSend)(buf,sel_registerName("unfilteredResourceOptions")));
  auto* m=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<8;i++) m[i]=0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
  [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding]; [cb commit];
  uint64_t t0=nowNs(); bool hb=false; while(nowNs()-t0<300000000ull){ if(m[4].load()){ hb=true; break; } }
  printf("V %d: heartbeat %s %.0f us;", v, hb?"seen after":"NOT seen in", (nowNs()-t0)/1e3);
  std::vector<double> rt; int lost=0;
  if(hb) for(int k=1;k<=500;k++){ uint64_t a=nowNs(); m[0].store(k,std::memory_order_release);
    while(m[1].load(std::memory_order_acquire)!=(uint32_t)k){ if(nowNs()-a>50000000ull){ lost++; break; } }
    rt.push_back((nowNs()-a)/1e3); if(lost>2) break; uint64_t g=nowNs(); while(nowNs()-g<30000){} }
  uint32_t h1=m[4].load(); uint64_t w=nowNs(); while(nowNs()-w<1000000){} uint32_t h2=m[4].load();
  m[2].store(1); { uint64_t s2=nowNs(); while(cb.status<MTLCommandBufferStatusCompleted && nowNs()-s2<3000000000ull){} if(cb.status<MTLCommandBufferStatusCompleted){ printf(" kernel did not see stop in 3 s\n"); _exit(0); } }
  double run=cb.GPUEndTime-cb.GPUStartTime; uint32_t iters=m[4].load();
  printf(" %.2f us/iter, CPU sees %u heartbeats/ms;", run*1e6/iters, h2-h1);
  if(rt.empty()) printf(" no round trips\n"); else { std::sort(rt.begin(),rt.end()); printf(" round trips %zu lost %d: median %.2f p10 %.2f p90 %.2f max %.1f us\n", rt.size(), lost, rt[rt.size()/2], rt[rt.size()/10], rt[9*rt.size()/10], rt.back()); }
}}
