#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void wait(coherent(device) volatile device int* box [[buffer(0)]], device atomic_int* seen [[buffer(1)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  for (uint it = 0; it < 400000000u; it++) {
    atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);
    int v = box[0];
    if (v != 0) { atomic_store_explicit(&seen[0], v, memory_order_relaxed); atomic_store_explicit(&seen[1], int(it), memory_order_relaxed); return; }
  }
  atomic_store_explicit(&seen[0], -1, memory_order_relaxed);
})";
int main(int argc,char**argv){ @autoreleasepool{
  int variant = argc>1 ? atoi(argv[1]) : 0;
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  MTLCompileOptions* co=[MTLCompileOptions new]; co.languageVersion=MTLLanguageVersion3_2; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:co error:&e]; if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLComputePipelineState> pw=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"wait"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked; if(variant==1) o|=MTLResourceCPUCacheModeWriteCombined;
  id<MTLBuffer> box, seen=[d newBufferWithLength:64 options:o];
  if(variant==2){ void* p=nullptr; posix_memalign(&p, 16384, 16384); memset(p,0,16384); box=[d newBufferWithBytesNoCopy:p length:16384 options:o deallocator:nil]; }
  else box=[d newBufferWithLength:64 options:o];
  auto* B=(std::atomic<int>*)box.contents; auto* S=(std::atomic<int>*)seen.contents; B[0]=0; S[0]=0; S[1]=0;
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:pw]; [en setBuffer:box offset:0 atIndex:0]; [en setBuffer:seen offset:0 atIndex:1];
  [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding]; [cb commit];
  double t0=hostNs(); while(cb.status < MTLCommandBufferStatusScheduled && hostNs()-t0<1e9){}
  double ts=hostNs(); while(hostNs()-ts<5e6){} // let the kernel start spinning (5ms)
  double w=hostNs(); B[0].store(7, std::memory_order_seq_cst);
  [cb waitUntilCompleted]; double done=hostNs();
  printf("variant %d: box written %.1fms after scheduling; GPU saw %d after %d polls; CPU write -> GPU kernel end %.1fus (GPUEnd-write), completion seen %.1fus after write\n",
    variant, (w-ts)/1e6+5, S[0].load(), S[1].load(), (cb.GPUEndTime*1e9 - w)/1e3, (done-w)/1e3);
}}
