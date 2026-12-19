// Launch latency with private MTLCommandQueueDescriptor options.
// usage: lowlat N gap_us mode opts
//   mode 0: submit on demand, wait on a signal event; mode 1: pre-submitted (3 deep), gated by a `go` event
//   opts: comma list of sync, lsig, lwait, noasync, nohazard, noiofence, qos<N>, none,
//         prof<size> (deadline profile from newProfileWithExecutionSize:), dl<us> (commitWithDeadline: now + us, mach ticks),
//         dlns<us> (same, deadline in ns), cwus (commitAndWaitUntilSubmitted), pump (dispatchAvailableCompletionNotifications after each launch),
//         late (go is [device newLateEvalEvent]), sched (done signaled with encodeSignalEventScheduled:value:),
//         amask<hex> (done signaled with encodeSignalEvent:value:agentMask:),
//         ui (this thread at QOS_CLASS_USER_INTERACTIVE),
//         many<N> (create and keep N shared events before go and done, to push their IDs up),
//         depth<N> (mode 1: N buffers pre-submitted, default 3),
//         wblock (wait with [done waitUntilSignaledValue:timeoutMS:]), wlisten (MTLSharedEventListener block sets a flag, spun on),
//         wpwfe (public: check done.signaledValue, then wfe until the ~1 us event stream wakes the core),
//         wwfe (ldaxr on the event's value page + wfe: the core sleeps until the line is written),
//         assert<T> (hold an IOGPUMetalDeviceAssertion of type T, options 0)
// env LOWLAT_QFLAGS=<hex>: OR these bits into the kernel queue-creation flags (args+0x408; bit0 hazard tracking,
//   bit1 no IO fencing, bit2 low-latency wait event, bit3 lock parameter buffer), via a swizzle of
//   -[IOGPUMetalCommandQueue initWithDevice:descriptor:args:argsSize:]
#import <Metal/Metal.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <vector>
#include <algorithm>
#include <string>
#include <unistd.h>
#include <atomic>
#include <mach/mach_time.h>
#include <pthread/qos.h>
static uint64_t nowNs(){ return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void spinNs(uint64_t ns){ uint64_t s=nowNs(); while(nowNs()-s<ns){} }
static uint64_t gWakes=0; static uint32_t gExtraFlags=0; static IMP gOrigInit=nullptr; static uint32_t gSeenFlags=0;
static id myInit(id self, SEL _cmd, id dev, id desc, void* args, unsigned int size){
  if(size>=0x40c){ uint32_t* f=(uint32_t*)((char*)args+0x408); gSeenFlags=*f; *f|=gExtraFlags; }
  return ((id(*)(id,SEL,id,id,void*,unsigned int))gOrigInit)(self,_cmd,dev,desc,args,size); }
static void setB(id o,const char* s,BOOL v){ SEL sel=sel_registerName(s); if(![o respondsToSelector:sel]){ printf("no %s\n",s); exit(1);} ((void(*)(id,SEL,BOOL))objc_msgSend)(o,sel,v); }
static const char* src = "#include <metal_stdlib>\nusing namespace metal;\nkernel void k(device int* a [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i==0) a[0]+=1; }";
int main(int argc,char**argv){ @autoreleasepool{
  int N=atoi(argv[1]); uint64_t gapNs=atof(argv[2])*1000; int mode=atoi(argv[3]); std::string opts=argv[4];
  if(opts.find("ui")!=std::string::npos) pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); NSError* e=nil;
  if(const char* xf=getenv("LOWLAT_QFLAGS")){ gExtraFlags=(uint32_t)strtoul(xf,nullptr,16);
    Method m=class_getInstanceMethod(objc_getClass("IOGPUMetalCommandQueue"),sel_registerName("initWithDevice:descriptor:args:argsSize:"));
    if(!m){ printf("no init to swizzle\n"); return 1; } gOrigInit=method_setImplementation(m,(IMP)myInit); }
  MTLCommandQueueDescriptor* qd=[MTLCommandQueueDescriptor new];
  if(opts.find("sync")!=std::string::npos) setB(qd,"setCommitSynchronously:",YES);
  if(opts.find("lsig")!=std::string::npos) setB(qd,"setEnableLowLatencySignalSharedEvent:",YES);
  if(opts.find("lwait")!=std::string::npos) setB(qd,"setEnableLowLatencyWaitSharedEvent:",YES);
  if(opts.find("noasync")!=std::string::npos) setB(qd,"setDisableAsyncCompletionDispatch:",YES);
  if(opts.find("nohazard")!=std::string::npos) setB(qd,"setDisableCrossQueueHazardTracking:",YES);
  if(opts.find("noiofence")!=std::string::npos) setB(qd,"setDisableIOFencing:",YES);
  size_t qp=opts.find("qos"); if(qp!=std::string::npos){ setB(qd,"setCommitsWithQoS:",YES); ((void(*)(id,SEL,unsigned long))objc_msgSend)(qd,sel_registerName("setQosLevel:"),strtoul(opts.c_str()+qp+3,nullptr,10)); }
  id assertion=nil; size_t ap=opts.find("assert"); if(ap!=std::string::npos){ unsigned long long t=strtoull(opts.c_str()+ap+6,nullptr,10);
    typedef id (*InitFn)(__attribute__((ns_consumed)) id, SEL, id, unsigned long long, unsigned long long) __attribute__((ns_returns_retained));
    assertion=((InitFn)objc_msgSend)([objc_getClass("IOGPUMetalDeviceAssertion") alloc],sel_registerName("initWithDevice:assertionType:options:"),d,t,0ull);
    if(!assertion){ printf("assertion type %llu refused\n",t); return 2; } }
  id<MTLCommandQueue> q=[d newCommandQueueWithDescriptor:qd];
  if(!q){ printf("queue creation failed (flags seen 0x%x, extra 0x%x)\n",gSeenFlags,gExtraFlags); return 1; }
  if(gOrigInit) printf("queue flags 0x%x | extra 0x%x\n",gSeenFlags,gExtraFlags);
  id<MTLCounterSet> ts=nil; for(id<MTLCounterSet> cs in d.counterSets) if([cs.name isEqualToString:MTLCommonCounterSetTimestamp]) ts=cs;
  id<MTLLibrary> lib=[d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
  id<MTLComputePipelineState> ps=[d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
  id<MTLBuffer> buf=[d newBufferWithLength:64 options:MTLResourceStorageModeShared|MTLResourceHazardTrackingModeUntracked];
  NSMutableArray* keep=[NSMutableArray new]; size_t np=opts.find("many"); if(np!=std::string::npos){ long k=strtol(opts.c_str()+np+4,nullptr,10); for(long j=0;j<k;j++) [keep addObject:[d newSharedEvent]]; }
  id<MTLSharedEvent> go=[d newSharedEvent], done=[d newSharedEvent];
  printf("go id %u, done id %u\n",*(uint32_t*)((char*)(__bridge void*)go+8),*(uint32_t*)((char*)(__bridge void*)done+8));
  if(opts.find("late")!=std::string::npos){ go=((id(*)(id,SEL))objc_msgSend)(d,sel_registerName("newLateEvalEvent")); printf("late eval event %s\n",[NSStringFromClass([go class]) UTF8String]); }
  bool sched=opts.find("sched")!=std::string::npos;
  int waitMode=opts.find("wpwfe")!=std::string::npos?4:opts.find("wblock")!=std::string::npos?1:opts.find("wlisten")!=std::string::npos?2:opts.find("wwfe")!=std::string::npos?3:0;
  std::atomic<uint64_t> heard{0}; std::atomic<uint64_t>* hp=&heard; MTLSharedEventListener* listener=waitMode==2?[[MTLSharedEventListener alloc] initWithDispatchQueue:dispatch_queue_create("l",DISPATCH_QUEUE_SERIAL)]:nil;
  uint64_t volatile* donePage=*(uint64_t* volatile*)((char*)(__bridge void*)done+0x10);
  long amask=-1; size_t mp=opts.find("amask"); if(mp!=std::string::npos) amask=strtol(opts.c_str()+mp+5,nullptr,16);
  int depth=3; { size_t q2=opts.find("depth"); if(q2!=std::string::npos) depth=atoi(opts.c_str()+q2+5); } MTLCounterSampleBufferDescriptor* sd=[MTLCounterSampleBufferDescriptor new]; sd.counterSet=ts; sd.sampleCount=2*(N+depth); sd.storageMode=MTLStorageModeShared;
  id<MTLCounterSampleBuffer> sb=[d newCounterSampleBufferWithDescriptor:sd error:&e];
  id prof=nil; size_t pp=opts.find("prof"); if(pp!=std::string::npos){ prof=((id(*)(id,SEL,unsigned long long))objc_msgSend)(d,sel_registerName("newProfileWithExecutionSize:"),strtoull(opts.c_str()+pp+4,nullptr,10)); printf("profile %s\n",[[prof description] UTF8String]); }
  long dlUs=-1; bool dlNs=false; size_t dp=opts.find("dlns"); if(dp!=std::string::npos){ dlNs=true; dlUs=strtol(opts.c_str()+dp+4,nullptr,10);} else { dp=opts.find("dl"); if(dp!=std::string::npos) dlUs=strtol(opts.c_str()+dp+2,nullptr,10); }
  bool cwus=opts.find("cwus")!=std::string::npos, pump=opts.find("pump")!=std::string::npos;
  uint64_t next=0; std::deque<id<MTLCommandBuffer>> inflight;
  auto make=[&](bool gated)->id<MTLCommandBuffer>{ next++; id<MTLCommandBuffer> cb;
    if(prof){ MTLCommandBufferDescriptor* bd=[MTLCommandBufferDescriptor new]; bd.retainedReferences=NO; ((void(*)(id,SEL,id))objc_msgSend)(bd,sel_registerName("setDeadlineProfile:"),prof); cb=[q commandBufferWithDescriptor:bd]; }
    else cb=[q commandBufferWithUnretainedReferences]; if(gated) [cb encodeWaitForEvent:go value:next];
    MTLComputePassDescriptor* pd=[MTLComputePassDescriptor computePassDescriptor];
    pd.sampleBufferAttachments[0].sampleBuffer=sb; pd.sampleBufferAttachments[0].startOfEncoderSampleIndex=2*(next-1); pd.sampleBufferAttachments[0].endOfEncoderSampleIndex=2*(next-1)+1;
    id<MTLComputeCommandEncoder> en=[cb computeCommandEncoderWithDescriptor:pd]; [en setComputePipelineState:ps]; [en setBuffer:buf offset:0 atIndex:0];
    [en dispatchThreads:MTLSizeMake(32,1,1) threadsPerThreadgroup:MTLSizeMake(32,1,1)]; [en endEncoding];
    if(sched) ((void(*)(id,SEL,id,unsigned long long))objc_msgSend)(cb,sel_registerName("encodeSignalEventScheduled:value:"),done,next); else
    if(amask>=0) ((void(*)(id,SEL,id,unsigned long long,unsigned long long))objc_msgSend)(cb,sel_registerName("encodeSignalEvent:value:agentMask:"),done,next,(unsigned long long)amask); else
    [cb encodeSignalEvent:done value:next]; return cb; };
  std::vector<uint64_t> t0(N), t1(N), t2(N);
  if(mode==1) for(int k=0;k<depth;k++){ id<MTLCommandBuffer> cb=make(true); [cb commit]; inflight.push_back(cb); }
  usleep(300000);
  for(int it=0; it<N; it++){ @autoreleasepool{
    spinNs(gapNs); uint64_t v=it+1;
    if(mode==0){ id<MTLCommandBuffer> cb=make(false); t0[it]=nowNs();
      if(dlUs>=0){ uint64_t dl = dlNs ? clock_gettime_nsec_np(CLOCK_UPTIME_RAW)+dlUs*1000 : mach_absolute_time()+dlUs*24; ((void(*)(id,SEL,unsigned long long))objc_msgSend)(cb,sel_registerName("commitWithDeadline:"),dl); }
      else if(cwus) ((BOOL(*)(id,SEL))objc_msgSend)(cb,sel_registerName("commitAndWaitUntilSubmitted"));
      else [cb commit]; }
    else { t0[it]=nowNs(); go.signaledValue=v; t1[it]=nowNs(); }
    if(waitMode==1) [done waitUntilSignaledValue:v timeoutMS:1000];
    else if(waitMode==2){ [done notifyListener:listener atValue:v block:^(id<MTLSharedEvent>,uint64_t x){ hp->store(x,std::memory_order_release); }]; while(hp->load(std::memory_order_acquire)<v){} }
    else if(waitMode==3){ uint64_t x; for(;;){ asm volatile("ldaxr %0, [%1]" : "=r"(x) : "r"(donePage) : "memory"); if(x>=v) break; asm volatile("wfe" ::: "memory"); gWakes++; } asm volatile("clrex" ::: "memory"); }
    else if(waitMode==4){ while(done.signaledValue<v){ asm volatile("wfe" ::: "memory"); gWakes++; } }
    else while(done.signaledValue<v){}
    t2[it]=nowNs();
    if(pump) ((void(*)(id,SEL))objc_msgSend)(q,sel_registerName("dispatchAvailableCompletionNotifications"));
    if(mode==1){ inflight.pop_front(); id<MTLCommandBuffer> cb=make(true); [cb commit]; inflight.push_back(cb); } } }
  if(mode==1){ go.signaledValue=next; for(id<MTLCommandBuffer> cb: inflight) [cb waitUntilCompleted]; }
  usleep(50000);
  NSData* data=[sb resolveCounterRange:NSMakeRange(0,2*N)]; auto* S=(MTLCounterResultTimestamp const*)data.bytes;
  std::vector<double> st,es,tot,sg;
  for(int it=20; it<N; it++){ st.push_back((S[2*it].timestamp-t0[it])/1e3); es.push_back((t2[it]-S[2*it+1].timestamp)/1e3); tot.push_back((t2[it]-t0[it])/1e3); if(mode==1) sg.push_back((t1[it]-t0[it])/1e3); }
  auto med=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[v.size()/2]; };
  auto p90=[](std::vector<double> v){ std::sort(v.begin(),v.end()); return v[9*v.size()/10]; };
  (void)assertion;
  if(mode==1) printf("signal call median %.2f us\n", med(sg));
  if(waitMode>=3) printf("wfe wake-ups per wait: %.1f\n", gWakes/(double)N);
  printf("mode %d gap %4.0f %-22s start %6.1f  end->seen %5.1f  total %6.1f (p90 %6.1f)\n", mode, gapNs/1e3, opts.c_str(), med(st), med(es), med(tot), p90(tot));
}}
