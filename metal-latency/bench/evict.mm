// Persistent kernel mailbox with GPU cache eviction: between polls, one SIMD group touches K lines at a
// stride S (bytes) of a private buffer, to push the mailbox lines out of the GPU caches so that the CPU's
// writes are read again and the GPU's writes reach memory. Mode 'seq': touch K*S bytes sequentially instead.
// usage: evict K S [seq] [store]   (store: the eviction touches are stores, not loads)
// m[0] CPU->GPU value, m[1] GPU echo, m[2] stop, m[4] GPU heartbeat
#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
struct P { uint K; uint strideWords; uint seq; uint store; };
kernel void k(device atomic_uint* m [[buffer(0)]], device atomic_uint* ev [[buffer(1)]], constant P& p [[buffer(2)]],
              uint lane [[thread_index_in_simdgroup]]) {
  uint last = 0, acc = 0;
  for (uint it = 0; it < 400000000u; it++) {
    if (lane == 0) {
      uint s = atomic_load_explicit(&m[0], memory_order_relaxed);
      if (s != last) { atomic_store_explicit(&m[1], s, memory_order_relaxed); last = s; }
      atomic_store_explicit(&m[4], it + 1, memory_order_relaxed);
    }
    if (p.seq) { uint n = p.K * p.strideWords; for (uint w = lane * 16; w < n; w += 32 * 16) {
        if (p.store) atomic_store_explicit(&ev[w], it, memory_order_relaxed); else acc += atomic_load_explicit(&ev[w], memory_order_relaxed); } }
    else { for (uint j = lane; j < p.K; j += 32) { uint w = (j + 1) * p.strideWords;
        if (p.store) atomic_store_explicit(&ev[w], it, memory_order_relaxed); else acc += atomic_load_explicit(&ev[w], memory_order_relaxed); } }
    atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);
    if (simd_broadcast_first(atomic_load_explicit(&m[2], memory_order_relaxed))) break;
  }
  if (acc == 0xdeadbeef) atomic_store_explicit(&m[5], acc, memory_order_relaxed);
})";
struct P { uint32_t K, strideWords, seq, store; };
int main(int argc,char**argv){ @autoreleasepool{
  P p{(uint32_t)atoi(argv[1]), (uint32_t)(atol(argv[2])/4), 0, 0};
  for(int a=3;a<argc;a++){ if(!strcmp(argv[a],"seq")) p.seq=1; if(!strcmp(argv[a],"store")) p.store=1; }
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue]; NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e]; if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  MTLComputePipelineDescriptor* pd=[MTLComputePipelineDescriptor new]; pd.computeFunction=[lib newFunctionWithName:@"k"]; pd.forwardProgressUsage=MTLForwardProgressUsageWeak;
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e]; if(!ps){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  size_t evBytes=(size_t)(p.K+2)*p.strideWords*4+4096; id<MTLBuffer> ev=[d newBufferWithLength:evBytes options:MTLResourceStorageModePrivate|MTLResourceHazardTrackingModeUntracked];
  if(!ev){ printf("no eviction buffer of %zu bytes\n",evBytes); return 1; }
  auto* m=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<8;i++) m[i]=0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0]; [en setBuffer:ev offset:0 atIndex:1]; [en setBytes:&p length:sizeof p atIndex:2];
  [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; [cb commit];
  uint64_t t0=nowNs(); bool hb=false; while(nowNs()-t0<300000000ull){ if(m[4].load()){ hb=true; break; } }
  double hbUs=(nowNs()-t0)/1e3;
  std::vector<double> rt; int lost=0;
  if(hb) for(int k=1;k<=200;k++){ uint64_t a=nowNs(); m[0].store(k,std::memory_order_release);
    while(m[1].load(std::memory_order_acquire)!=(uint32_t)k){ if(nowNs()-a>50000000ull){ lost++; break; } }
    rt.push_back((nowNs()-a)/1e3); if(lost>2) break; uint64_t g=nowNs(); while(nowNs()-g<30000){} }
  uint32_t hb1=m[4].load(); uint64_t w=nowNs(); while(nowNs()-w<1000000){} uint32_t hb2=m[4].load();
  m[2].store(1); [cb waitUntilCompleted];
  uint32_t iters=m[4].load(); double run=(cb.GPUEndTime-cb.GPUStartTime);
  printf("K %4u S %8lu %s%s: heartbeat %s %.0f us, poll %.2f us/iter, CPU sees %u iters/ms;", p.K, (unsigned long)p.strideWords*4, p.seq?"seq ":"", p.store?"store":"load ", hb?"seen after":"NOT seen in", hbUs, run*1e6/iters, hb2-hb1);
  if(rt.empty()) printf(" no round trips\n"); else { std::sort(rt.begin(),rt.end()); printf(" round trips %zu lost %d median %.1f p10 %.1f p90 %.1f us\n", rt.size(), lost, rt[rt.size()/2], rt[rt.size()/10], rt[9*rt.size()/10]); }
}}
