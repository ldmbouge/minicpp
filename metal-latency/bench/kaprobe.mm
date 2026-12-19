// Launch latency with a keep-alive thread on its own queue.
// usage: kaprobe N gap_us ka_kind ka_period_us
//   ka_kind 0 off, 1 empty command buffer, 2 16-byte blit fill, 3 tiny compute, 4 CPU spin only (no Metal)
// The keep-alive keeps at most one buffer in flight: it commits the next one when the last has
// completed and ka_period_us have passed since the last commit.
#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>
#include <algorithm>
#include <unistd.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc, char** argv){ @autoreleasepool{
  int N=atoi(argv[1]); uint64_t gapNs=atof(argv[2])*1000; int kind=atoi(argv[3]); uint64_t per=atof(argv[4])*1000;
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:o], kab=[d newBufferWithLength:64 options:o];
  id<MTLCommandQueue> q=[d newCommandQueue], kq=[d newCommandQueue]; id<MTLSharedEvent> done=[d newSharedEvent];
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*N; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  std::atomic<bool> stop{false}; std::atomic<long> kaCount{0};
  std::thread ka([&]{ if(!kind) return; if(kind==4){ volatile long x=0; while(!stop) x=x+1; return; } id<MTLCommandBuffer> last=nil; uint64_t lastT=0;
    while(!stop){ @autoreleasepool{
      if(last && last.status<MTLCommandBufferStatusCompleted) continue;
      if(nowNs()-lastT<per) continue;
      id<MTLCommandBuffer> cb=[kq commandBufferWithUnretainedReferences];
      if(kind==2){ id<MTLBlitCommandEncoder> b=[cb blitCommandEncoder]; [b fillBuffer:kab range:NSMakeRange(0,16) value:1]; [b endEncoding]; }
      if(kind==3){ id<MTLComputeCommandEncoder> c=[cb computeCommandEncoder]; [c setComputePipelineState:ps]; [c setBuffer:kab offset:0 atIndex:0];
        [c dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [c endEncoding]; }
      lastT=nowNs(); [cb commit]; last=cb; kaCount++; } } });
  std::vector<uint64_t> t0(N), t2(N);
  usleep(300000); uint64_t tBegin=nowNs(); long kaBegin=kaCount;
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs);
    id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
    MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
    pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*it; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*it+1;
    id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
    [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
    [cb encodeSignalEvent:done value:it+1];
    t0[it]=nowNs(); [cb commit];
    while(done.signaledValue<(uint64_t)(it+1)){}
    t2[it]=nowNs(); } }
  double secs=(nowNs()-tBegin)/1e9; long kaN=kaCount-kaBegin;
  stop=true; ka.join(); usleep(100000);
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes;
  std::vector<double> st, run, es, tot;
  for(int it=20; it<N; it++){ st.push_back((S[2*it].timestamp-t0[it])/1e3); run.push_back((S[2*it+1].timestamp-S[2*it].timestamp)/1e3);
    es.push_back((t2[it]-S[2*it+1].timestamp)/1e3); tot.push_back((t2[it]-t0[it])/1e3); }
  auto med=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[v.size()/2]; };
  auto p90=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[9*v.size()/10]; };
  printf("gap %4.0f ka kind %d period %5.0f  ka/s %6.0f | commit->start %6.1f  run %4.1f  end->seen %5.1f  total %6.1f (p90 %6.1f)\n",
    gapNs/1e3, kind, per/1e3, kaN/secs, med(st), med(run), med(es), med(tot), p90(tot));
}}
