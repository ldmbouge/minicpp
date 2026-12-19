// Persistent-kernel mailbox in a buffer whose kernel resource flags (IOGPUNewResourceArgs +0x14) get
// extra bits: -[IOGPUMetalResource initWithDevice:remoteStorageResource:options:args:argsSize:] is swizzled to OR (or clear)
// bits for the mailbox only, before the original builds the args and calls IOGPUResourceCreate.
// The swizzle does not catch it (IOGPU calls that method directly): run under lldb instead, see
// resflags.sh, which rewrites args+0x14 at IOGPUResourceCreate for the mailbox only.
// usage: resflags or_hex clear_hex   (prints the flags the kernel got, then whether the CPU and the
//   running kernel see each other: heartbeat, round trips)
#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include <unistd.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static IMP gOrig=nullptr; static bool gTarget=false, gLog=false; static uint32_t gOr=0, gClear=0, gBefore=0, gAfter=0; static unsigned gSize=0;
static id myInit(id self, SEL _cmd, id dev, id remote, unsigned long long opts, void* args, unsigned int size){
  uint32_t* f=(uint32_t*)((char*)args+0x14);
  if(gTarget){ gBefore=*f; *f=(*f&~gClear)|gOr; gSize=size; }
  id r=((id(*)(id,SEL,id,id,unsigned long long,void*,unsigned int))gOrig)(self,_cmd,dev,remote,opts,args,size);
  if(gTarget) gAfter=*f;
  if(gLog) printf("  init options 0x%llx flags 0x%x size %u\n",opts,*f,size);
  return r; }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device atomic_uint* m [[buffer(0)]], uint tid [[thread_position_in_grid]]) {
  if (tid != 0) return;
  uint last = 0;
  for (uint it = 1; it < 400000000u; it++) {
    uint s = atomic_load_explicit(&m[0], memory_order_relaxed);
    if (s != last) { atomic_store_explicit(&m[1], s, memory_order_relaxed); last = s; }
    atomic_fetch_add_explicit(&m[4], 1, memory_order_relaxed);
    atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);
    if (atomic_load_explicit(&m[2], memory_order_relaxed)) return;
  }
})";
extern "C" __attribute__((noinline)) void beforeMailbox(){ asm volatile(""); }
int main(int argc,char**argv){ @autoreleasepool{ setvbuf(stdout,nullptr,_IONBF,0);
  gOr=argc>1?strtoul(argv[1],nullptr,16):0; gClear=argc>2?strtoul(argv[2],nullptr,16):0; gLog=getenv("RESFLAGS_LOG")!=nullptr;
  Method m=class_getInstanceMethod(objc_getClass("IOGPUMetalResource"),sel_registerName("initWithDevice:remoteStorageResource:options:args:argsSize:"));
  gOrig=method_setImplementation(m,(IMP)myInit);
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue]; NSError* e=nil;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  MTLComputePipelineDescriptor* pd=[MTLComputePipelineDescriptor new]; pd.computeFunction=[lib newFunctionWithName:@"k"]; pd.forwardProgressUsage=MTLForwardProgressUsageWeak;
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
  beforeMailbox(); gTarget=true; id<MTLBuffer> buf=[d newBufferWithLength:(16<<20) options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked]; gTarget=false;
  printf("or 0x%08x clear 0x%08x: flags 0x%x -> 0x%x;", gOr, gClear, gBefore, gAfter);
  if(!buf){ printf(" buffer refused\n"); return 0; }
  auto* mb=(std::atomic<uint32_t>*)buf.contents; for(int i=0;i<8;i++) mb[i]=0;
  id<MTLCommandBuffer> cb=[q commandBuffer]; id<MTLComputeCommandEncoder> en=[cb computeCommandEncoder];
  [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
  [en dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)]; [en endEncoding]; [cb commit];
  uint64_t t0=nowNs(); bool hb=false; while(nowNs()-t0<100000000ull){ if(mb[4].load()){ hb=true; break; } }
  printf(" heartbeat %s %.0f us;", hb?"seen after":"NOT seen in", (nowNs()-t0)/1e3);
  std::vector<double> rt; int lost=0;
  if(hb) for(int k=1;k<=300;k++){ uint64_t a=nowNs(); mb[0].store(k,std::memory_order_release);
    while(mb[1].load(std::memory_order_acquire)!=(uint32_t)k){ if(nowNs()-a>10000000ull){ lost++; break; } }
    rt.push_back((nowNs()-a)/1e3); if(lost>2) break; uint64_t g=nowNs(); while(nowNs()-g<20000){} }
  if(rt.empty()) printf(" no round trips"); else { std::sort(rt.begin(),rt.end()); printf(" round trips %zu lost %d median %.2f p90 %.2f us", rt.size(), lost, rt[rt.size()/2], rt[9*rt.size()/10]); }
  mb[2].store(1); uint64_t s2=nowNs(); while(cb.status<MTLCommandBufferStatusCompleted && nowNs()-s2<2000000000ull){}
  printf(" [%s]\n", cb.status==MTLCommandBufferStatusCompleted?"stopped":cb.status==MTLCommandBufferStatusError?"error":"did not see stop");
  _exit(0);
}}
