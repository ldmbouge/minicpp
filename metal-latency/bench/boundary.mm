#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
// poll: one thread; if an earlier dispatch already saw the value, exit; else poll box for P iterations.
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void poll(device atomic_int* box [[buffer(0)]], device atomic_int* state [[buffer(1)]], constant int2& arg [[buffer(2)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  if (atomic_load_explicit(&state[0], memory_order_relaxed) != 0) return;
  for (int it = 0; it < arg.y; it++) {
    if (atomic_load_explicit(&box[0], memory_order_relaxed) != 0) {
      atomic_store_explicit(&state[0], 1, memory_order_relaxed);
      atomic_store_explicit(&state[1], arg.x, memory_order_relaxed);   // which dispatch saw it
      return;
    }
  }
})";
int main(int argc,char**argv){ @autoreleasepool{
  int M = 400, P = atoi(argv[1]); int perEncoder = atoi(argv[2]); // 1: one encoder per dispatch, 0: all dispatches in one encoder with barriers
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> pp=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"poll"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  id<MTLBuffer> box=[d newBufferWithLength:64 options:o], st=[d newBufferWithLength:64 options:o];
  auto* B=(std::atomic<int>*)box.contents; auto* S=(std::atomic<int>*)st.contents; B[0]=0; S[0]=0; S[1]=-1;
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*M+4; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLCommandBuffer> cb=[q commandBuffer];
  id<MTLComputeCommandEncoder> en=nil;
  for(int k=0;k<M;k++){
    if(perEncoder || k==0){ MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
      if(perEncoder){ pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*k; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*k+1; }
      en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:pp]; [en setBuffer:box offset:0 atIndex:0]; [en setBuffer:st offset:0 atIndex:1]; }
    int arg[2]={k,P}; [en setBytes:arg length:8 atIndex:2];
    [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
    if(perEncoder) [en endEncoding]; else [en memoryBarrierWithScope:MTLBarrierScopeBuffers];
  }
  if(!perEncoder) [en endEncoding];
  [cb commit]; while(cb.status<MTLCommandBufferStatusScheduled){} usleep(1000);
  double w=hostNs(); B[0].store(1);
  double seenSt=0; while(true){ if(S[0].load()!=0){seenSt=hostNs();break;} if(cb.status>=MTLCommandBufferStatusCompleted) break; }
  [cb waitUntilCompleted]; double done=hostNs();
  double gpuStart=cb.GPUStartTime*1e9, gpuEnd=cb.GPUEndTime*1e9; int k=S[1].load();
  printf("%s, %d polls/dispatch: buffer ran %.0fus (%.1fus/dispatch); box written %.0fus after GPU start; seen by dispatch %d",
     perEncoder?"encoder per dispatch":"one encoder + barriers", P, (gpuEnd-gpuStart)/1e3, (gpuEnd-gpuStart)/1e3/M, (w-gpuStart)/1e3, k);
  if(perEncoder && k>=0){ NSData* dd=[sb resolveCounterRange:NSMakeRange(0,2*M)]; auto* T=(MTLCounterResultTimestamp const*)dd.bytes; printf(", which ended %.1fus after the write", (T[2*k+1].timestamp-w)/1e3); }
  else if(k>=0) printf(" (~%.1fus after the write by dispatch count)", (gpuStart + (k+1)*(gpuEnd-gpuStart)/M - w)/1e3);
  printf("; CPU saw the GPU's flag %s; buffer done %.1fus after write\n", seenSt? "before completion":"only at completion", (done-w)/1e3);
}}
