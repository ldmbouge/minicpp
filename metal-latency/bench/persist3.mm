// Persistent kernel with the macOS 27 pipeline options (optimizeForPersistentKernel, forwardProgressUsage).
// One thread echoes a CPU-written mailbox value. usage: persist3 variant: bit0 yield_simdgroup, bit1 optimizeForPersistentKernel (else forward progress Weak), bit2 SIMDGroupParallel
// m[0] CPU->GPU value, m[1] GPU echo, m[2] stop, m[4] GPU heartbeat
#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <algorithm>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(coherent(device) device atomic_uint* m [[buffer(0)]], constant uint& yieldIt [[buffer(1)]], uint tid [[thread_position_in_grid]]) {
  if (tid != 0) return;
  uint last = 0;
  for (uint it = 0; it < 2000000000u; it++) {
    uint s = atomic_load_explicit(&m[0], memory_order_relaxed);
    if (s != last) { atomic_store_explicit(&m[1], s, memory_order_relaxed); last = s; }
    atomic_fetch_add_explicit(&m[4], 1, memory_order_relaxed);
    atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);
    if (atomic_load_explicit(&m[2], memory_order_relaxed)) return;
#if defined(USE_YIELD)
    if (yieldIt) yield_simdgroup(yieldIt);
#endif
  }
})";
int main(int argc,char**argv){ @autoreleasepool{
  int v=atoi(argv[1]);
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue];
  MTLCompileOptions* co=[MTLCompileOptions new]; if(v&1) co.preprocessorMacros=@{@"USE_YIELD":@1};
  NSError* e=nil; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:co error:&e];
  if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  MTLComputePipelineDescriptor* pd=[MTLComputePipelineDescriptor new]; pd.computeFunction=[lib newFunctionWithName:@"k"];
  if(v&2){ pd.optimizeForPersistentKernel=YES; pd.forwardProgressUsage=(v&4)?MTLForwardProgressUsageSIMDGroupParallel:MTLForwardProgressUsageAutomatic; }
  else pd.forwardProgressUsage=MTLForwardProgressUsageWeak;
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
  if(!ps){printf("pipeline: %s\n",e.localizedDescription.UTF8String);return 1;}
  printf("variant %d: forwardProgressUsage=%ld recommendedTG=%lu\n", v, (long)ps.forwardProgressUsage, (unsigned long)[ps recommendedPersistentThreadgroupsPerGridForThreadsPerThreadgroup:MTLSizeMake(32,1,1)]);
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  auto* m=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<8;i++) m[i]=0;
  uint32_t y=(v&1)?1:0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0]; [en setBytes:&y length:4 atIndex:1];
  [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding]; [cb commit];
  uint64_t t0=nowNs(); while(m[4].load()==0 && nowNs()-t0<2000000000ull){}
  printf("  first heartbeat after %.1f us\n",(nowNs()-t0)/1e3);
  std::vector<double> rt; int lost=0;
  for(int k=1;k<=50;k++){ uint64_t a=nowNs(); m[0].store(k,std::memory_order_release);
    while(m[1].load(std::memory_order_acquire)!=(uint32_t)k){ if(nowNs()-a>500000000ull){ lost++; break; } }
    rt.push_back((nowNs()-a)/1e3); if(lost>2) break; uint64_t g=nowNs(); while(nowNs()-g<20000){} }
  std::sort(rt.begin(),rt.end());
  printf("  round trips %zu lost %d: median %.1f us  p10 %.1f  p90 %.1f  max %.1f\n", rt.size(), lost, rt[rt.size()/2], rt[rt.size()/10], rt[9*rt.size()/10], rt.back());
  m[2].store(1); [cb waitUntilCompleted];
  printf("  done: heartbeat=%u status=%ld %s\n", m[4].load(), (long)cb.status, cb.error?cb.error.localizedDescription.UTF8String:"");
}}
