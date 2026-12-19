// Pre-submitted, event-gated launches with kdebug markers (class DBG_APPS=0x21, subclass 0x99, debugid 0x2199000N)
// and GPU timestamps. Each command buffer waits on `go`, runs one tiny dispatch, signals `done`; `depth` are in flight.
// Markers: 1 = before the CPU signals go, 2 = signal returned, 3 = CPU saw done, 4 = next buffer committed.
// usage: ktpresub N gap_us csv [lwait]  (lwait: queue with the private enableLowLatencyWaitSharedEvent)
#import <Metal/Metal.h>
#import <objc/message.h>
extern "C" int kdebug_trace(uint32_t code, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4);
#include <sys/kdebug.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>
#include <unistd.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
#define MARK(code, a) kdebug_trace(KDBG_CODE(DBG_APPS, 0x99, code), a, 0, 0, 0)
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc, char** argv){ @autoreleasepool{
  int N=atoi(argv[1]); uint64_t gapNs=atof(argv[2])*1000; const char* csv=argv[3]; int const depth=3;
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  MTLCommandQueueDescriptor* qd=[MTLCommandQueueDescriptor new];
  if(argc>4 && !strcmp(argv[4],"lwait")) ((void(*)(id,SEL,BOOL))objc_msgSend)(qd,sel_registerName("setEnableLowLatencyWaitSharedEvent:"),YES);
  id<MTLCommandQueue> q=[d newCommandQueueWithDescriptor:qd]; id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*(N+depth); sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  std::vector<uint64_t> t0(N), t1(N), t2(N); std::deque<id<MTLCommandBuffer>> inflight; uint64_t next=0;
  auto submitOne=[&](){ next++; id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; [cb encodeWaitForEvent:go value:next];
    MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
    pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*(next-1); pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*(next-1)+1;
    id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
    [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
    [cb encodeSignalEvent:done value:next]; [cb commit]; inflight.push_back(cb); };
  for(int k=0;k<depth;k++) submitOne();
  usleep(300000);
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs); uint64_t v=it+1;
    t0[it]=nowNs(); MARK(1, it); go.signaledValue=v; MARK(2, it); t1[it]=nowNs();
    while(done.signaledValue<v){}
    MARK(3, it); t2[it]=nowNs();
    inflight.pop_front(); submitOne(); MARK(4, it); } }
  go.signaledValue=next; for(id<MTLCommandBuffer> cb: inflight) [cb waitUntilCompleted];
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes;
  FILE* f=fopen(csv,"w"); fprintf(f,"it,commit_ns,commit_ret_ns,gpu_start_ns,gpu_end_ns,seen_ns\n");
  for(int it=0; it<N; it++) fprintf(f,"%d,%llu,%llu,%llu,%llu,%llu\n", it, t0[it], t1[it], S[2*it].timestamp, S[2*it+1].timestamp, t2[it]);
  fclose(f); printf("wrote %s (%d launches)\n", csv, N);
}}
