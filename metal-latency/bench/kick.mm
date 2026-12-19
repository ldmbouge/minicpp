#import <Metal/Metal.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <algorithm>
#include <unistd.h>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static void waitNs(double ns){ double s=hostNs(); if(ns>2e6) usleep((ns-1e6)/1e3); while(hostNs()-s<ns){} }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc,char**argv){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:o], kbuf=[d newBufferWithLength:64 options:o];
  id<MTLCommandQueue> q=[d newCommandQueue], kq=[d newCommandQueue];
  id<MTLSharedEvent> done=[d newSharedEvent], kev=[d newSharedEvent]; uint64_t val=0, kval=0;
  int const N = argc>1 ? atoi(argv[1]) : 300;
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=4096; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  auto dispatch=[&](id<MTLCommandBuffer> cb, id<MTLBuffer> b, int sample){
     MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
     if(sample>=0){ pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*sample; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*sample+1; }
     id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:b offset:0 atIndex:0];
     [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding]; };
  // kick kinds: 0 none, 1 empty command buffer, 2 tiny dispatch on another queue, 3 CPU signals a shared event, 4 tiny dispatch on the same queue
  auto kick=[&](int kind){
    if(kind==1){ id<MTLCommandBuffer> cb=[kq commandBufferWithUnretainedReferences]; [cb commit]; }
    if(kind==2){ id<MTLCommandBuffer> cb=[kq commandBufferWithUnretainedReferences]; dispatch(cb,kbuf,-1); [cb commit]; }
    if(kind==3){ kval++; kev.signaledValue=kval; }
    if(kind==4){ id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; dispatch(cb,kbuf,-1); [cb commit]; } };
  const char* kname[]={"no kick","empty command buffer","tiny dispatch, other queue","CPU signals an event","tiny dispatch, same queue"};
  std::vector<double> gaps={20e3, 200e3, 1e6, 3e6, 10e6};
  std::vector<int> kinds = {0,1,2,3,4}; std::vector<double> leads={0, 20e3, 50e3};
  printf("%-28s %-8s %-6s | %-8s %-9s %-8s | %s\n","kick","idle","lead","start","end->seen","total","(medians, us)");
  for(double gap: gaps) for(int kind: kinds) for(double lead: leads){ if(kind==0 && lead>0) continue;
    std::vector<double> st, es, tot;
    for(int it=0; it<N; it++){ @autoreleasepool{
      waitNs(gap - (kind? lead:0)); if(kind) kick(kind); if(kind) waitNs(lead);
      int sIdx = it % 2000;
      double t0=hostNs(); id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences]; dispatch(cb,buf,sIdx); val++; [cb encodeSignalEvent:done value:val]; [cb commit];
      while(done.signaledValue<val){} double t1=hostNs();
      NSData* dd=[sb resolveCounterRange:NSMakeRange(2*sIdx,2)]; auto* T=(MTLCounterResultTimestamp const*)dd.bytes;
      st.push_back((T[0].timestamp-t0)/1e3); es.push_back((t1-T[1].timestamp)/1e3); tot.push_back((t1-t0)/1e3); } }
    auto med=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[v.size()/2]; };
    printf("%-28s %6.2fms %4.0fus | %8.1f %9.1f %8.1f\n", kname[kind], gap/1e6, kind?lead/1e3:0, med(st), med(es), med(tot)); fflush(stdout);
  }
}}
