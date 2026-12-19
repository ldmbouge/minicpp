#import <Metal/Metal.h>
#include <atomic>
#include <cstdio>
#include <deque>
#include <vector>
#include <algorithm>
static double hostNs(){ return double(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
static void spinNs(double ns){double s=hostNs(); while(hostNs()-s<ns){}}
// wait: one thread polls box[0] until it equals want[0] (or gives up after maxIter). work: echoes inputs to out.
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void wait(device atomic_int* box [[buffer(0)]], constant int& want [[buffer(1)]], device int* gaveUp [[buffer(2)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  for (uint it = 0; it < 200000000u; it++)
    if (atomic_load_explicit(&box[0], memory_order_relaxed) == want) return;
  gaveUp[0] = want;
}
kernel void work(device int const* in [[buffer(0)]], device atomic_int* out [[buffer(1)]], uint i [[thread_position_in_grid]]) {
  if (i == 0) { atomic_store_explicit(&out[1], in[1] * 2, memory_order_relaxed); atomic_store_explicit(&out[0], in[0], memory_order_relaxed); }
})";
int main(int argc, char** argv){ @autoreleasepool{
  double gapUs = argc > 1 ? atof(argv[1]) : 20; int const N = argc > 2 ? atoi(argv[2]) : 2000; int volatileBox = argc > 3 ? atoi(argv[3]) : 0;
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e]; if(!lib){printf("%s\n",e.localizedDescription.UTF8String);return 1;}
  id<MTLComputePipelineState> pw=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"wait"] error:&e], pk=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"work"] error:&e];
  MTLResourceOptions o=MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked;
  if (volatileBox) o |= MTLResourceCPUCacheModeWriteCombined;
  id<MTLBuffer> box=[d newBufferWithLength:64 options:o], in=[d newBufferWithLength:64 options:o], out=[d newBufferWithLength:64 options:o], gu=[d newBufferWithLength:64 options:o];
  auto* B=(std::atomic<int>*)box.contents; int* I=(int*)in.contents; auto* O=(std::atomic<int>*)out.contents; B[0]=0; ((int*)gu.contents)[0]=0;
  id<MTLCommandQueue> q=[d newCommandQueue]; id<MTLSharedEvent> done=[d newSharedEvent];
  MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=4*N+16; sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  std::deque<id<MTLCommandBuffer>> fl; int next=0;
  auto submitOne=[&](){ next++; int want=next; id<MTLCommandBuffer> cb=[q commandBufferWithUnretainedReferences];
     MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor]; pd.dispatchType=MTLDispatchTypeSerial;
     pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*next; pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*next+1;
     id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd];
     [en setComputePipelineState:pw]; [en setBuffer:box offset:0 atIndex:0]; [en setBytes:&want length:4 atIndex:1]; [en setBuffer:gu offset:0 atIndex:2];
     [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
     [en memoryBarrierWithScope:MTLBarrierScopeBuffers];
     [en setComputePipelineState:pk]; [en setBuffer:in offset:0 atIndex:0]; [en setBuffer:out offset:0 atIndex:1];
     [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
     [cb encodeSignalEvent:done value:next]; [cb commit]; fl.push_back(cb); };
  int const depth=2; for(int k=0;k<depth;k++) submitOne();
  std::vector<double> sig(N+1), seenEv(N+1), seenWord(N+1); int bad=0;
  for(int it=1; it<=N; it++){ @autoreleasepool{ spinNs(gapUs*1000); I[0]=-it; I[1]=it;
     sig[it]=hostNs(); B[0].store(it, std::memory_order_release);
     while(O[0].load(std::memory_order_acquire)!=-it){} seenWord[it]=hostNs();
     while(done.signaledValue<(uint64_t)it){} seenEv[it]=hostNs();
     if(O[1].load()!=2*it) bad++;
     fl.pop_front(); submitOne(); } }
  B[0].store(next); for(auto cb: fl) [cb waitUntilCompleted];
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N+2)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes;
  std::vector<double> enc, a, w, c, tot; int skipped=0;
  for(int it=20; it<=N; it++){ double s=S[2*it].timestamp, en=S[2*it+1].timestamp; if(s==0||en==0||s>1e30){skipped++;continue;}
    a.push_back((en-sig[it])/1e3); w.push_back((seenWord[it]-sig[it])/1e3); c.push_back((seenEv[it]-en)/1e3); tot.push_back((seenEv[it]-sig[it])/1e3); }
  auto pct=[](std::vector<double> v,double p){std::sort(v.begin(),v.end()); return v[size_t(p*(v.size()-1))];};
  printf("gap %.0fus, %d launches%s, wrong=%d, waiter gave up=%d\n", gapUs, N, volatileBox?" (write-combined box)":"", bad, ((int*)gu.contents)[0]);
  printf("  CPU writes mailbox -> encoder ends on GPU  : median %6.1fus p90 %6.1f\n", pct(a,.5), pct(a,.9));
  printf("  CPU writes mailbox -> CPU sees output word : median %6.1fus p90 %6.1f p99 %6.1f\n", pct(w,.5), pct(w,.9), pct(w,.99));
  printf("  encoder end -> CPU sees done event         : median %6.1fus\n", pct(c,.5));
  printf("  CPU writes mailbox -> done event           : median %6.1fus p90 %6.1f\n", pct(tot,.5), pct(tot,.9));
}}
