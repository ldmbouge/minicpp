// Many launches in one command buffer: K segments "wait go=i, dispatch, signal done=i", committed once;
// the CPU sets go=i and waits for done=i, launch after launch, with no encoding or commit per launch.
// usage: manywait N K gap_us opts   (N launches, K per command buffer, a new buffer committed each K;
//   opts: lwait = queue with the private enableLowLatencyWaitSharedEvent, none)
#import <Metal/Metal.h>
#import <objc/message.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc,char**argv){ @autoreleasepool{
  int N=atoi(argv[1]), K=atoi(argv[2]); uint64_t gapNs=atof(argv[3])*1000; std::string opts=argc>4?argv[4]:"none";
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  MTLCommandQueueDescriptor* qd=[MTLCommandQueueDescriptor new];
  if(opts.find("lwait")!=std::string::npos) ((void(*)(id,SEL,BOOL))objc_msgSend)(qd,sel_registerName("setEnableLowLatencyWaitSharedEvent:"),YES);
  id<MTLCommandQueue> q=[d newCommandQueueWithDescriptor:qd];
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*(N+2*K); sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  uint64_t next=0; std::vector<id<MTLCommandBuffer>> cbs;
  auto commitBatch=[&](){ id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
    for(int j=0;j<K;j++){ next++; [cb encodeWaitForEvent:go value:next];
      MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
      pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*(next-1); pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*(next-1)+1;
      id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
      [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
      [cb encodeSignalEvent:done value:next]; }
    [cb commit]; cbs.push_back(cb); };
  commitBatch(); commitBatch(); // two batches ahead
  usleep(300000);
  std::vector<uint64_t> t0(N), t2(N); int stalls=0;
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs); uint64_t v=it+1;
    t0[it]=nowNs(); go.signaledValue=v;
    uint64_t lim=nowNs()+1000000000ull; while(done.signaledValue<v){ if(nowNs()>lim){ printf("launch %d never completed\n",it); return 3; } }
    t2[it]=nowNs();
    if(v%K==0 && next<(uint64_t)N+K) commitBatch(); } }
  go.signaledValue=next; for(id<MTLCommandBuffer> cb: cbs) [cb waitUntilCompleted];
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes;
  std::vector<double> st,es,tot;
  for(int it=20; it<N; it++){ st.push_back(((double)S[2*it].timestamp-(double)t0[it])/1e3); es.push_back(((double)t2[it]-(double)S[2*it+1].timestamp)/1e3); tot.push_back((t2[it]-t0[it])/1e3); }
  auto med=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[v.size()/2]; };
  auto p90=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[9*v.size()/10]; };
  (void)stalls;
  printf("K %4d gap %4.0f %-6s start %6.1f  end->seen %5.1f  total %6.1f (p90 %6.1f)\n", K, gapNs/1e3, opts.c_str(), med(st), med(es), med(tot), p90(tot));
}}
