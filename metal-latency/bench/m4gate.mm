// Metal 4 launch latency: commit on demand vs pre-submitted behind a queue-level event wait.
// usage: m4gate N gap_us mode opts
//   mode 0: [q commit] + [q signalEvent:done] on demand; mode 1: pre-submitted 3 deep, each behind [q waitForEvent:go value:v]
//   opts: comma list of sme (private MTL4CommandQueueDescriptor supportMTLEvent), lockpb (lockParameterBufferSizeToMax), none
// env M4_QCLEAR=<hex>: clear these bits first. M4_QFLAGS=<hex>: OR these bits into the kernel queue-creation flags (args+0x408), via a swizzle of
//   -[IOGPUMetal4CommandQueue initIOGPUMTL4CommandQueue:descriptor:args:argsSize:] (bit2 = low-latency wait event on the classic queue)
#import <Metal/Metal.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <algorithm>
#include <string>
#include <unistd.h>
#include <mach/mach_time.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
static uint32_t gClear=0, gExtra=0, gSeen=0xffffffff; static IMP gOrig=nullptr;
static id myInit(id self, SEL _cmd, id dev, id desc, void* args, unsigned int size){
  if(size>=0x40c){ uint32_t* f=(uint32_t*)((char*)args+0x408); gSeen=*f; *f=(*f&~gClear)|gExtra; }
  return ((id(*)(id,SEL,id,id,void*,unsigned int))gOrig)(self,_cmd,dev,desc,args,size); }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc,char**argv){ @autoreleasepool{
  int N=atoi(argv[1]); uint64_t gapNs=atof(argv[2])*1000; int mode=atoi(argv[3]); std::string opts=argc>4?argv[4]:"none";
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  if(const char* xf=getenv("M4_QFLAGS")) gExtra=(uint32_t)strtoul(xf,nullptr,16);
  if(const char* xc=getenv("M4_QCLEAR")) gClear=(uint32_t)strtoul(xc,nullptr,16);
  { Method m=class_getInstanceMethod(objc_getClass("IOGPUMetal4CommandQueue"),sel_registerName("initIOGPUMTL4CommandQueue:descriptor:args:argsSize:"));
    if(m) gOrig=method_setImplementation(m,(IMP)myInit); else printf("no init to swizzle\n"); }
  MTL4CommandQueueDescriptor* qd=[MTL4CommandQueueDescriptor new];
  if(opts.find("sme")!=std::string::npos) ((void(*)(id,SEL,BOOL))objc_msgSend)(qd,sel_registerName("setSupportMTLEvent:"),YES);
  if(opts.find("lockpb")!=std::string::npos) ((void(*)(id,SEL,BOOL))objc_msgSend)(qd,sel_registerName("setLockParameterBufferSizeToMax:"),YES);
  id<MTL4CommandQueue> q=[d newMTL4CommandQueueWithDescriptor:qd error:&e];
  if(!q){ printf("queue failed: %s\n",[[e description] UTF8String]); return 1; }
  printf("queue %s flags 0x%x, clear 0x%x, extra 0x%x\n",[NSStringFromClass([(id)q class]) UTF8String],gSeen,gClear,gExtra);
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared];
  MTLResidencySetDescriptor* rd=[MTLResidencySetDescriptor new]; id<MTLResidencySet> rs=[d newResidencySetWithDescriptor:rd error:&e];
  [rs addAllocation:buf]; [rs commit]; [q addResidencySet:rs];
  MTL4ArgumentTableDescriptor* ad=[MTL4ArgumentTableDescriptor new]; ad.maxBufferBindCount=1;
  id<MTL4ArgumentTable> at=[d newArgumentTableWithDescriptor:ad error:&e]; [at setAddress:buf.gpuAddress atIndex:0];
  int const depth=3;
  MTL4CounterHeapDescriptor* hd=[MTL4CounterHeapDescriptor new]; hd.type=MTL4CounterHeapTypeTimestamp; hd.count=2*depth;
  id<MTL4CounterHeap> heap=[d newCounterHeapWithDescriptor:hd error:&e];
  if(!heap){ printf("heap failed: %s\n",[[e description] UTF8String]); return 1; }
  double freq=(double)[d queryTimestampFrequency]; printf("timestamp frequency %.0f Hz\n",freq);
  id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  std::vector<id<MTL4CommandBuffer>> cbs; std::vector<id<MTL4CommandAllocator>> als;
  for(int s=0;s<depth;s++){ als.push_back([d newCommandAllocator]); cbs.push_back([d newCommandBuffer]); }
  // a committed MTL4 command buffer cannot be committed again (commitFillArgs asserts): re-encode the slot each time
  auto encode=[&](uint64_t v){ int s=(v-1)%depth; id<MTL4CommandAllocator> al=als[s]; id<MTL4CommandBuffer> cb=cbs[s]; [al reset];
    [cb beginCommandBufferWithAllocator:al]; id<MTL4ComputeCommandEncoder> en=[cb computeCommandEncoder];
    [en writeTimestampWithGranularity:MTL4TimestampGranularityPrecise intoHeap:heap atIndex:2*s];
    [en setComputePipelineState:ps]; [en setArgumentTable:at];
    [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)];
    [en writeTimestampWithGranularity:MTL4TimestampGranularityPrecise intoHeap:heap atIndex:2*s+1];
    [en endEncoding]; [cb endCommandBuffer]; };
  auto submit=[&](uint64_t v, bool gated){ id<MTL4CommandBuffer> list[1]={cbs[(v-1)%depth]};
    if(gated) [q waitForEvent:go value:v]; [q commit:list count:1]; [q signalEvent:done value:v]; };
  auto toNs=[&](uint64_t t){ return freq>0 ? (uint64_t)(t*(1e9/freq)) : t; };
  std::vector<double> st,es,tot,sg;
  if(mode==1) for(uint64_t v=1;v<=depth;v++){ encode(v); submit(v,true); }
  usleep(300000);
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs); uint64_t v=it+1, t0, t1=0;
    if(mode==0){ encode(v); t0=nowNs(); submit(v,false); } else { t0=nowNs(); go.signaledValue=v; t1=nowNs(); }
    uint64_t lim=nowNs()+1000000000ull; bool ok=true; while(done.signaledValue<v){ if(nowNs()>lim){ ok=false; break; } }
    uint64_t t2=nowNs(); if(!ok){ printf("no completion at launch %d\n",it); return 3; }
    int s=(v-1)%depth; NSData* data=[heap resolveCounterRange:NSMakeRange(2*s,2)]; auto* T=(MTL4TimestampHeapEntry const*)data.bytes;
    if(it>=20){ st.push_back(((double)toNs(T[0].timestamp)-(double)t0)/1e3); es.push_back(((double)t2-(double)toNs(T[1].timestamp))/1e3);
      tot.push_back((t2-t0)/1e3); if(mode==1) sg.push_back((t1-t0)/1e3); }
    if(mode==1){ encode(v+depth); submit(v+depth,true); } } }
  if(mode==1){ go.signaledValue=N+depth; [done waitUntilSignaledValue:N+depth timeoutMS:1000]; }
  auto med=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[v.size()/2]; };
  auto p90=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[9*v.size()/10]; };
  if(mode==1) printf("signal call median %.2f us\n", med(sg));
  printf("MTL4 mode %d gap %4.0f %-10s start %6.1f  end->seen %5.1f  total %6.1f (p90 %6.1f)\n", mode, gapNs/1e3, opts.c_str(), med(st), med(es), med(tot), p90(tot));
}}
