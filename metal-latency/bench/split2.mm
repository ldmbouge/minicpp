#import <Metal/Metal.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <vector>
#include <algorithm>
#include <mach/mach_time.h>
#include <thread>
#include <pthread.h>
#include <cstdlib>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static void spinNs(double ns){double s=hostNs(); while(hostNs()-s<ns){}}
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device atomic_int* out [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_add_explicit(&out[0], 1, memory_order_relaxed); })";
static const char* warmSrc="#include <metal_stdlib>\nusing namespace metal;\nkernel void w(device float* a [[buffer(0)]], uint i [[thread_position_in_grid]]){ float x=a[i%64]; for(int k=0;k<20000;k++) x=fma(x,1.0001f,0.5f); if(x==12345.f) a[0]=x; }";
int main(int argc,char**argv){ @autoreleasepool{
  int warm = argc>1 && strchr(argv[1],'w'), qos = argc>1 && strchr(argv[1],'q');
  if(qos) pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  printf("variant: %s%s\n", warm?"GPU kept busy by another queue ":"", qos?"user-interactive QoS":""); 
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  printf("stage-boundary sampling: %d, dispatch-boundary: %d\n", [d supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary], [d supportsCounterSampling:MTLCounterSamplingPointAtDispatchBoundary]);
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  if(!ts){printf("no timestamp counter set\n");return 1;}
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> out=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  int const N=2000;
  std::atomic<bool> stop{false}; std::thread wt;
  if(warm){ id<MTLLibrary> wl=[d newLibraryWithSource:[NSString stringWithUTF8String:warmSrc] options:nil error:&e]; id<MTLComputePipelineState> wps=[d newComputePipelineStateWithFunction:[wl newFunctionWithName:@"w"] error:&e];
    id<MTLCommandQueue> wq=[d newCommandQueue]; id<MTLBuffer> wb=[d newBufferWithLength:256 options:MTLResourceStorageModeShared];
    wt=std::thread([=,&stop]{ while(!stop){ @autoreleasepool{ id<MTLCommandBuffer> cb=[wq commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder]; [en setComputePipelineState:wps]; [en setBuffer:wb offset:0 atIndex:0]; [en dispatchThreads:MTLSizeMake(64,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; [cb commit]; [cb waitUntilCompleted]; } } });
    usleep(300000); }
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*N+8; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e]; if(!sb){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  // GPU<->CPU clock mapping (two samples, linear)
  MTLTimestamp c0,g0,c1,g1; [d sampleTimestamps:&c0 gpuTimestamp:&g0];
  std::vector<double> sig(N+1), seen(N+1);
  std::deque<id<MTLCommandBuffer>> fl; uint64_t next=0;
  auto submitOne=[&](){ next++; id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; [cb encodeWaitForEvent:go value:next];
     MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
     pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*next; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*next+1;
     id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:out offset:0 atIndex:0];
     [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
     [cb encodeSignalEvent:done value:next]; [cb commit]; fl.push_back(cb); };
  for(int k=0;k<3;k++) submitOne();
  for(int it=1; it<=N; it++){ @autoreleasepool{ spinNs(20000); sig[it]=hostNs(); go.signaledValue=it; while(done.signaledValue<(uint64_t)it){} seen[it]=hostNs(); fl.front(); fl.pop_front(); if(next<(uint64_t)N) submitOne(); } }
  for(auto cb: fl) [cb waitUntilCompleted]; stop=true; if(wt.joinable()) wt.join();
  [d sampleTimestamps:&c1 gpuTimestamp:&g1];
  if(0) printf("c0=%llu mach=%llu uptime_ns=%llu g0=%llu c1-c0=%llu g1-g0=%llu\n", c0, mach_absolute_time(), clock_gettime_nsec_np(CLOCK_UPTIME_RAW), g0, c1-c0, g1-g0);
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N+2)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes; if(0) printf("S[100]=%llu S[101]=%llu\n", S[100].timestamp, S[101].timestamp);
  static mach_timebase_info_data_t tb; mach_timebase_info(&tb);
  auto toHostNs=[&](uint64_t g){ return double(g); };
  std::vector<double> a,b,c,tot;
  for(int it=50; it<=N; it++){ double s=toHostNs(S[2*it].timestamp), en=toHostNs(S[2*it+1].timestamp);
    a.push_back((s-sig[it])/1e3); b.push_back((en-s)/1e3); c.push_back((seen[it]-en)/1e3); tot.push_back((seen[it]-sig[it])/1e3); }
  auto med=[](std::vector<double> v){std::sort(v.begin(),v.end()); return v[v.size()/2];};
  printf("pre-submitted, gated by event; medians over %zu launches\n", a.size());
  printf("  CPU signals go -> dispatch starts on GPU : %6.1fus\n  dispatch runs                            : %6.1fus\n  dispatch ends -> CPU sees done event     : %6.1fus\n  total                                    : %6.1fus\n", med(a), med(b), med(c), med(tot));
}}
