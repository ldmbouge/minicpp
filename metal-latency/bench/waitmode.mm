// One tiny dispatch at a time, three ways to wait for it; optional GPU timestamps.
// mode 0: encodeSignalEvent + spin on signaledValue; 1: spin on cb.status; 2: kernel writes it+1 to a shared flag, spin on it.
// usage: waitmode N gap_us mode counters(0/1) csv
#import <Metal/Metal.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <unistd.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device atomic_uint* a [[buffer(0)]], constant uint& v [[buffer(1)]], uint i [[thread_position_in_grid]]) { if (i==0) atomic_store_explicit(a, v, memory_order_relaxed); }";
int main(int argc, char** argv){ @autoreleasepool{
  int N=atoi(argv[1]); uint64_t gapNs=atof(argv[2])*1000; int mode=atoi(argv[3]); int ctr=atoi(argv[4]); const char* csv=argv[5];
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  volatile uint32_t* flag=(volatile uint32_t*)buf.contents; *flag=0;
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> done=[d newSharedEvent];
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*N; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  std::vector<uint64_t> t0(N), t2(N), t3(N); int timeouts=0;
  usleep(300000);
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs);
    id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
    MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
    if(ctr){ pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*it; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*it+1; }
    id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
    uint32_t v=it+1; [en setBytes:&v length:4 atIndex:1];
    [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
    if(mode==0) [cb encodeSignalEvent:done value:it+1];
    t0[it]=nowNs(); [cb commit];
    uint64_t lim=t0[it]+50000000;
    if(mode==0){ while(done.signaledValue<(uint64_t)(it+1)){} t2[it]=nowNs(); }
    else if(mode==1){ while(cb.status<MTLCommandBufferStatusCompleted){} t2[it]=nowNs(); }
    else { while(*flag!=v){ if(nowNs()>lim){timeouts++;break;} } t2[it]=nowNs(); }
    [cb waitUntilCompleted]; t3[it]=nowNs(); } }
  usleep(100000);
  FILE* f=fopen(csv,"w"); fprintf(f,"it,commit_ns,gpu_start_ns,gpu_end_ns,seen_ns,completed_ns\n");
  MTLCounterResultTimestamp const* S=nullptr; NSData* data=nil;
  if(ctr){ data=[sb resolveCounterRange:NSMakeRange(0,2*N)]; S=(MTLCounterResultTimestamp const*)data.bytes; }
  for(int it=0; it<N; it++) fprintf(f,"%d,%llu,%llu,%llu,%llu,%llu\n", it, t0[it], S?S[2*it].timestamp:0, S?S[2*it+1].timestamp:0, t2[it], t3[it]);
  fclose(f); if(timeouts) printf("timeouts %d\n",timeouts);
}}
