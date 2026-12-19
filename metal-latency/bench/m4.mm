#import <Metal/Metal.h>
#include <chrono>
#include <cstdio>
#include <vector>
#include <algorithm>
using clk = std::chrono::steady_clock;
static double us(clk::time_point a, clk::time_point b){return std::chrono::duration<double>(b-a).count()*1e6;}
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
static void spin(double usec){auto s=clk::now(); volatile double x=0; while(us(s,clk::now())<usec) x=x+1;}
static void report(const char* name, std::vector<double> v){ std::sort(v.begin(),v.end()); size_t N=v.size(); printf("  %-34s median %6.1fus p10 %6.1f p90 %6.1f\n", name, v[N/2], v[N/10], v[9*N/10]); }
int main(){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); printf("%s, supports Metal 4: %d\n", d.name.UTF8String, [d supportsFamily:MTLGPUFamilyMetal4]);
  NSError* e=nil; id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:4 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  id<MTLSharedEvent> ev=[d newSharedEvent]; uint64_t val=0;
  int const N=3000; double const gap=20;
  // Metal 3 baseline
  { id<MTLCommandQueue> q=[d newCommandQueue]; std::vector<double> w;
    for(int it=0;it<N;it++){ @autoreleasepool{ spin(gap); auto s=clk::now();
      id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
      [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
      [en dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
      val++; [cb encodeSignalEvent:ev value:val]; [cb commit]; while(ev.signaledValue<val){}
      w.push_back(us(s,clk::now())); } }
    report("Metal 3 (current code)", w); }
  // Metal 4
  id<MTL4CommandQueue> q4=[d newMTL4CommandQueue];
  MTLResidencySetDescriptor* rd=[MTLResidencySetDescriptor new]; id<MTLResidencySet> rs=[d newResidencySetWithDescriptor:rd error:&e];
  [rs addAllocation:buf]; [rs commit]; [q4 addResidencySet:rs];
  MTL4ArgumentTableDescriptor* ad=[MTL4ArgumentTableDescriptor new]; ad.maxBufferBindCount=1;
  id<MTL4ArgumentTable> at=[d newArgumentTableWithDescriptor:ad error:&e]; [at setAddress:buf.gpuAddress atIndex:0];
  id<MTL4CommandAllocator> alloc=[d newCommandAllocator]; id<MTL4CommandBuffer> cb4=[d newCommandBuffer];
  auto encode=[&](){ [cb4 beginCommandBufferWithAllocator:alloc]; id<MTL4ComputeCommandEncoder> en=[cb4 computeCommandEncoder];
      [en setComputePipelineState:ps]; [en setArgumentTable:at];
      [en dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; [cb4 endCommandBuffer]; };
  { std::vector<double> w;
    for(int it=0;it<N;it++){ @autoreleasepool{ spin(gap); auto s=clk::now();
      [alloc reset]; encode();
      id<MTL4CommandBuffer> list[1]={cb4}; [q4 commit:list count:1]; val++; [q4 signalEvent:ev value:val];
      while(ev.signaledValue<val){} w.push_back(us(s,clk::now())); } }
    report("Metal 4, encode each time", w); }
  { std::vector<double> w; [alloc reset]; encode(); int ok=1;
    for(int it=0;it<N;it++){ @autoreleasepool{ spin(gap); auto s=clk::now();
      id<MTL4CommandBuffer> list[1]={cb4}; [q4 commit:list count:1]; val++; [q4 signalEvent:ev value:val];
      auto t=clk::now(); while(ev.signaledValue<val){ if(us(t,clk::now())>1e6){ok=0;break;} } if(!ok) break; w.push_back(us(s,clk::now())); } }
    if(ok) report("Metal 4, re-commit pre-encoded", w); else printf("  re-commit pre-encoded: no completion\n"); }
  { std::vector<double> w; int ok=1;
    for(int it=0;it<N;it++){ @autoreleasepool{ spin(gap); auto s=clk::now();
      id<MTL4CommandBuffer> list[1]={cb4}; [q4 commit:list count:1]; val++; [q4 signalEvent:ev value:val];
      [ev waitUntilSignaledValue:val timeoutMS:1000]; w.push_back(us(s,clk::now())); } }
    report("Metal 4, re-commit, blocking wait", w); }
  printf("  counter=%d (expect %d)\n", *(int*)buf.contents, 64/64*0 + 4*N);
}}
