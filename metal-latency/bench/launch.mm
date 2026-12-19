#import <Metal/Metal.h>
#include <chrono>
#include <cstdio>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
static void spin(double usec){auto s=clk::now(); volatile double x=0; while(us(s,clk::now())<usec) x+=1;}
int main(){
  @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); printf("%s\n", d.name.UTF8String);
  id<MTLCommandQueue> q=[d newCommandQueue];
  NSError* e=nil; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:4 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  id<MTLSharedEvent> ev=[d newSharedEvent]; uint64_t val=0;
  auto run=[&](int mode,double gap,int N,int threads){
    std::vector<double> wall, gpu;
    for(int it=0;it<N;it++){
      @autoreleasepool{
      spin(gap);
      auto s=clk::now();
      id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
      id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
      [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
      [en dispatchThreads:MTLSizeMake(threads,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
      [en endEncoding];
      if(mode==0){ val++; [cb encodeSignalEvent:ev value:val]; [cb commit]; while(ev.signaledValue<val){} }
      else { [cb commit]; [cb waitUntilCompleted]; }
      auto t=clk::now(); wall.push_back(us(s,t));
      [cb waitUntilCompleted]; gpu.push_back((cb.GPUEndTime-cb.GPUStartTime)*1e6);
      }
    }
    std::sort(wall.begin(),wall.end()); std::sort(gpu.begin(),gpu.end());
    printf("  %-16s gap %5.0fus threads %6d : wall median %6.1fus p10 %6.1f p90 %6.1f | gpu median %6.1fus\n", mode==0?"event-spin":"waitUntilCompl", gap, threads, wall[N/2], wall[N/10], wall[9*N/10], gpu[N/2]);
  };
  for(double gap: {0.0, 20.0, 100.0, 1000.0}) for(int mode: {0,1}) run(mode,gap,2000,64);
  run(0,0,2000,15000); run(0,100,2000,15000);
  }
}
