#import <Metal/Metal.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <cstdio>
int main(){ @autoreleasepool{
  id<MTLDevice> d=MTLCreateSystemDefaultDevice(); id<MTLCommandQueue> q=[d newCommandQueue];
  const char* sels[]={"newPerformanceStateAssertion:error:","currentPerformanceState","enableConsistentPerfState:","disableConsistentPerfState","getConsistentPerfStateMappingTable","getConsistentPerfStateInfoAndReset:","removePerformanceStateAssertion:","supportsPerformanceStateAssertion","setGPUPriority:","setGPUPriority:offset:","getGPUPriority","commitCommandBuffer:wake:","qosLevel","commitsWithQoS","setBackgroundGPUPriority:","supportPriorityBand"};
  for(const char* s: sels){ SEL sel=sel_registerName(s); id obj = [d respondsToSelector:sel]? (id)d : ([q respondsToSelector:sel]? (id)q : nil); if(!obj){printf("%-40s not found\n",s);continue;}
    Method m=class_getInstanceMethod([obj class], sel); printf("%-40s %s  types=%s\n", s, obj==(id)d?"device":"queue", method_getTypeEncoding(m)); }
  printf("supportsPerformanceStateAssertion = %d\n", ((BOOL(*)(id,SEL))objc_msgSend)(d, sel_registerName("supportsPerformanceStateAssertion")));
  printf("currentPerformanceState = %ld\n", ((long(*)(id,SEL))objc_msgSend)(d, sel_registerName("currentPerformanceState")));
  printf("getGPUPriority = %ld, qosLevel = %ld, supportPriorityBand=%d\n", ((long(*)(id,SEL))objc_msgSend)(q, sel_registerName("getGPUPriority")), ((long(*)(id,SEL))objc_msgSend)(q, sel_registerName("qosLevel")), ((BOOL(*)(id,SEL))objc_msgSend)(d, sel_registerName("supportPriorityBand")));
  id tbl = ((id(*)(id,SEL))objc_msgSend)(d, sel_registerName("getConsistentPerfStateMappingTable")); printf("consistent perf state mapping table: %s\n", [[tbl description] UTF8String]);
}}
