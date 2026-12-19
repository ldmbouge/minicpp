#import <Metal/Metal.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
// mbox[0] = request seq (CPU writes), mbox[1] = ack seq (GPU writes), mbox[2] = stop, mbox[3] = payload result
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device atomic_uint* m [[buffer(0)]], uint tid [[thread_index_in_threadgroup]]) {
  threadgroup uint seq;
  uint last = atomic_load_explicit(&m[1], memory_order_relaxed);
  while (true) {
    if (tid == 0) {
      uint s;
      do { s = atomic_load_explicit(&m[0], memory_order_relaxed);
           if (atomic_load_explicit(&m[2], memory_order_relaxed)) { s = 0xffffffff; break; }
      } while (s == last);
      seq = s;
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
    uint s = seq;
    if (s == 0xffffffff) return;
    atomic_fetch_add_explicit(&m[3], 1, memory_order_relaxed);  // "work"
    threadgroup_barrier(mem_flags::mem_device);
    if (tid == 0) atomic_store_explicit(&m[1], s, memory_order_relaxed);
    last = s;
    threadgroup_barrier(mem_flags::mem_threadgroup);
  }
})";
int main(int argc,char**argv){
  @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice();
  id<MTLCommandQueue> q=[d newCommandQueue];
  NSError* e=nil; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:16 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  auto* m=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<4;i++) m[i]=0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
  [en dispatchThreadgroups:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(256,1,1)]; [en endEncoding]; [cb commit];
  double seconds = argc>1? atof(argv[1]) : 2;
  std::vector<double> lat; auto t0=clk::now(); uint32_t s=0; bool dead=false;
  while(us(t0,clk::now())<seconds*1e6){
    auto a=clk::now(); s++; m[0].store(s,std::memory_order_release);
    while(m[1].load(std::memory_order_acquire)!=s){ if(us(a,clk::now())>2e6){dead=true;break;} }
    if(dead) break;
    lat.push_back(us(a,clk::now()));
    auto g=clk::now(); volatile int x=0; while(us(g,clk::now())<20) x++; // CPU gap 20us
  }
  m[2].store(1); [cb waitUntilCompleted];
  printf("dead=%d lat=%zu m=%u %u %u %u status=%ld\n",dead,lat.size(),m[0].load(),m[1].load(),m[2].load(),m[3].load(),(long)cb.status); if(lat.empty()) return 0;
  std::sort(lat.begin(),lat.end()); size_t N=lat.size();
  printf("round trips %zu over %.1fs%s, median %.2fus p10 %.2f p90 %.2f p99 %.2f max %.1f, work=%u (expect %zu), status %ld %s\n", N, seconds, dead?" (GPU STOPPED RESPONDING)":"", lat[N/2], lat[N/10], lat[9*N/10], lat[99*N/100], lat[N-1], m[3].load()/256, N, (long)cb.status, cb.error? cb.error.localizedDescription.UTF8String:"");
  }
}
