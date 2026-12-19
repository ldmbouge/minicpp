#import <Metal/Metal.h>
#import <objc/message.h>
#include <cstdio>
int main(){ @autoreleasepool{
  id d=MTLCreateSystemDefaultDevice();
  const char* b[]={"supportsAtomicWaitNotify","supportsDeviceCoherency","supportsDeadlineProfile","supportsPerformanceStateAssertion","supportPriorityBand","lowPower","isLowPower","supportsConcurrentComputeDispatch","supportsStreamingCodecSignaling","compilerPropagatesThreadPriority"};
  for(const char* s: b){ SEL sel=sel_registerName(s); if([d respondsToSelector:sel]) printf("%-36s %d\n",s,((BOOL(*)(id,SEL))objc_msgSend)(d,sel)); else printf("%-36s (no)\n",s); }
  printf("currentPerformanceState %ld\n",((long(*)(id,SEL))objc_msgSend)(d,sel_registerName("currentPerformanceState")));
}}
