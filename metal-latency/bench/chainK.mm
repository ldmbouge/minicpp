#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <algorithm>
#include <unistd.h>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static void spinNs(double ns){double s=hostNs(); while(hostNs()-s<ns){}}
// box[0]: generation written by the CPU. ack[0]: last generation the GPU acknowledged.
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void poll(device atomic_int* box [[buffer(0)]], device atomic_int* ack [[buffer(1)]], constant int& P [[buffer(2)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  int const last = atomic_load_explicit(&ack[0], memory_order_relaxed);
  for (int it = 0; it < P; it++) {
    int const g = atomic_load_explicit(&box[0], memory_order_relaxed);
    if (g != last) { atomic_store_explicit(&ack[0], g, memory_order_relaxed); return; }
  }
})";
int main(int argc,char**argv){ @autoreleasepool{
  int P = atoi(argv[1]); int depth = argc>2? atoi(argv[2]) : 4; int K = argc>3? atoi(argv[3]) : 1; int N = 2000;
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> pp=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"poll"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> box=[d newBufferWithLength:64 options:o], ack=[d newBufferWithLength:64 options:o];
  auto* B=(std::atomic<int>*)box.contents; auto* A=(std::atomic<int>*)ack.contents; B[0]=0; A[0]=0;
  std::atomic<bool> stop{false}; std::atomic<long> completed{0};
  std::vector<std::thread> feeders;
  for(int f=0; f<K; f++) feeders.emplace_back([&,f]{ pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
    id<MTLCommandQueue> q=[d newCommandQueueWithMaxCommandBufferCount:256]; std::atomic<long> mySub{0}; auto myDone=std::make_shared<std::atomic<long>>(0); usleep(f*7);
    while(!stop){ if(mySub - myDone->load() >= depth){ continue; }
      @autoreleasepool{ id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
        id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder]; [en setComputePipelineState:pp]; [en setBuffer:box offset:0 atIndex:0]; [en setBuffer:ack offset:0 atIndex:1]; [en setBytes:&P length:4 atIndex:2];
        [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding];
        [cb addCompletedHandler:^(id<MTLCommandBuffer>){ completed++; (*myDone)++; }]; [cb commit]; mySub++; } } });
  usleep(200000);
  std::vector<double> lat; int lost=0; long c0=completed;  double t0=hostNs();
  for(int g=1; g<=N; g++){ spinNs(20000); double w=hostNs(); B[0].store(g); 
    while(A[0].load()!=g){ if(hostNs()-w>50e6){lost++;break;} } lat.push_back((hostNs()-w)/1e3); }
  double el=(hostNs()-t0)/1e9; long nb=completed-c0;
  stop=true; for(auto& t: feeders) t.join(); usleep(100000);
  std::sort(lat.begin(),lat.end());
  printf("K=%d queues P=%5d depth=%d: CPU write -> CPU sees GPU ack: median %7.1fus p10 %7.1f p90 %7.1f p99 %8.1f | lost %d | %.0f command buffers/s (%.1fus each)\n",
    K, P, depth, lat[N/2], lat[N/10], lat[9*N/10], lat[99*N/100], lost, nb/el, el*1e6/nb);
}}
