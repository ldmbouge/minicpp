#import <Metal/Metal.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
// m[0] CPU->GPU value, m[1] GPU echo of what it last saw, m[2] stop, m[4] GPU heartbeat
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(coherent(device) device atomic_uint* m [[buffer(0)]], uint tid [[thread_position_in_grid]]) {
  if (tid != 0) return;
  for (uint it = 0; it < 400000000u; it++) {
    uint s = atomic_load_explicit(&m[0], memory_order_relaxed);
    atomic_store_explicit(&m[1], s, memory_order_relaxed);
    atomic_fetch_add_explicit(&m[4], 1, memory_order_relaxed);
    atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);
    if (atomic_load_explicit(&m[2], memory_order_relaxed)) return;
  }
})";
int main(){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue];
  MTLCompileOptions* o=[MTLCompileOptions new]; o.languageVersion=MTLLanguageVersion3_2;
  NSError* e=nil; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:o error:&e];
  if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:32 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  auto* m=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<8;i++) m[i]=0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
  [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding]; [cb commit];
  auto t0=clk::now();
  for(int k=0;k<10;k++){ std::this_thread::sleep_for(std::chrono::milliseconds(50));
    printf("t=%6.0fus heartbeat=%u echo=%u status=%ld\n", us(t0,clk::now()), m[4].load(), m[1].load(), (long)cb.status); }
  m[0].store(42); auto a=clk::now();
  while(m[1].load()!=42 && us(a,clk::now())<3e6){}
  printf("echo of 42 after %.1fus (echo=%u)\n", us(a,clk::now()), m[1].load());
  m[2].store(1); [cb waitUntilCompleted];
  printf("done: heartbeat=%u status=%ld %s, ran %.1fms\n", m[4].load(), (long)cb.status, cb.error?cb.error.localizedDescription.UTF8String:"", (cb.GPUEndTime-cb.GPUStartTime)*1e3);
}}
