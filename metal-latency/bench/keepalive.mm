#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <algorithm>
#include <unistd.h>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static void waitNs(double ns){ double s=hostNs(); if(ns>2e6) usleep((ns-1e6)/1e3); while(hostNs()-s<ns){} }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:o], kbuf=[d newBufferWithLength:64 options:o];
  id<MTLCommandQueue> q=[d newCommandQueue], kq=[d newCommandQueue]; id<MTLSharedEvent> done=[d newSharedEvent]; uint64_t val=0;
  auto dispatch=[&](id<MTLCommandBuffer> cb, id<MTLBuffer> b){ id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder]; [en setComputePipelineState:ps]; [en setBuffer:b offset:0 atIndex:0];
     [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; };
  int const N=300;
  printf("%-22s | %s\n", "keep-alive period", "median launch->seen (us) at idle 0.02 / 0.2 / 1 / 3 / 10 ms     [keep-alive buffers/s]");
  for(double period: {0.0, 1000e3, 500e3, 250e3, 100e3}){
    std::atomic<bool> stop{false}; std::atomic<long> sent{0};
    std::thread ka; if(period>0) ka=std::thread([&]{ while(!stop){ @autoreleasepool{ id<MTLCommandBuffer> cb=[kq commandBufferWithUnretainedReferences]; dispatch(cb,kbuf); [cb commit]; sent++; } waitNs(period); } });
    usleep(50000); long s0=sent; double t0=hostNs();
    printf("%-22s |", period>0? [[NSString stringWithFormat:@"every %.0f us", period/1e3] UTF8String] : "none");
    for(double gap: {20e3, 200e3, 1e6, 3e6, 10e6}){
      std::vector<double> tot;
      for(int it=0; it<N; it++){ @autoreleasepool{ waitNs(gap);
        double a=hostNs(); id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; dispatch(cb,buf); val++; [cb encodeSignalEvent:done value:val]; [cb commit];
        while(done.signaledValue<val){} tot.push_back((hostNs()-a)/1e3); } }
      std::sort(tot.begin(),tot.end()); printf(" %7.1f", tot[N/2]); fflush(stdout); }
    double el=(hostNs()-t0)/1e9; printf("     [%.0f/s]\n", (sent-s0)/el);
    stop=true; if(ka.joinable()) ka.join();
  }
}}
