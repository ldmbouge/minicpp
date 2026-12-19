#import <Metal/Metal.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static void spin(double usec){auto s=clk::now(); volatile double x=0; while(us(s,clk::now())<usec) x=x+1;}
// in[0] = sequence number to echo, in[1] = value to add; out[0] = echo of seq (done flag), out[1] = in[1]*2 (checks the input was fresh)
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device int const* in [[buffer(0)]], device atomic_int* out [[buffer(1)]], uint i [[thread_position_in_grid]]) {
  if (i == 0) { atomic_store_explicit(&out[1], in[1] * 2, memory_order_relaxed); atomic_store_explicit(&out[0], in[0], memory_order_relaxed); }
})";
struct Stats{ std::vector<double> v; int bad=0; void report(const char* n){ std::sort(v.begin(),v.end()); size_t N=v.size(); printf("  %-52s median %6.1fus p10 %6.1f p90 %6.1f p99 %6.1f  wrong=%d\n", n, v[N/2], v[N/10], v[9*N/10], v[99*N/100], bad);} };
int main(){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> in=[d newBufferWithLength:64 options:o], out=[d newBufferWithLength:64 options:o], ind=[d newBufferWithLength:64 options:o];
  int* I=(int*)in.contents; auto* O=(std::atomic<int>*)out.contents; uint32_t* G=(uint32_t*)ind.contents; G[0]=2; G[1]=1; G[2]=1; // threadgroups for indirect dispatch
  id<MTLCommandQueue> q=[d newCommandQueue];
  id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  int const N=3000;
  auto encode=[&](id<MTLCommandBuffer> cb){ id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
      [en setComputePipelineState:ps]; [en setBuffer:in offset:0 atIndex:0]; [en setBuffer:out offset:0 atIndex:1];
      [en dispatchThreadgroupsWithIndirectBuffer:ind indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; };
  for(double gap: {20.0, 1000.0}){
    printf("CPU gap between launches %.0fus\n", gap);
    // A: baseline, submit on demand, wait on event
    { Stats s; uint64_t v=done.signaledValue;
      for(int it=1;it<=N;it++){ @autoreleasepool{ spin(gap); I[0]=it; I[1]=it; auto t=clk::now();
        id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; encode(cb); v++; [cb encodeSignalEvent:done value:v]; [cb commit];
        while(done.signaledValue<v){} s.v.push_back(us(t,clk::now())); if(O[1].load()!=2*it) s.bad++; } }
      s.report("A submit on demand, wait done-event"); }
    // B / C: pre-submitted, gated by go event; completion by done event (B) or by polling the echo word (C)
    for(int mode=0; mode<2; mode++){
      Stats s; int const depth=3; uint64_t g=go.signaledValue, dv=done.signaledValue; uint64_t next=g; std::deque<id<MTLCommandBuffer>> inflight;
      auto submitOne=[&](){ next++; id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; [cb encodeWaitForEvent:go value:next]; encode(cb); [cb encodeSignalEvent:done value:next - g + dv]; [cb commit]; inflight.push_back(cb); };
      for(int k=0;k<depth;k++) submitOne();
      for(int it=1;it<=N;it++){ @autoreleasepool{ spin(gap); I[0]=-it; I[1]=it; uint64_t mine=g+it; auto t=clk::now();
        go.signaledValue = mine;
        if(mode==0){ while(done.signaledValue < mine - g + dv){} }
        else { while(O[0].load(std::memory_order_acquire)!=-it){} }
        s.v.push_back(us(t,clk::now())); if(O[1].load()!=2*it) s.bad++;
        inflight.pop_front(); submitOne(); } }
      go.signaledValue = next; for(auto cb: inflight) [cb waitUntilCompleted];
      s.report(mode==0? "B pre-submitted, CPU signals go, wait done-event" : "C pre-submitted, CPU signals go, poll output word"); }
  }
}}
