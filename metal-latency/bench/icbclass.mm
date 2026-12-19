// Lists the methods and ivars of the driver's indirect command buffer class and its superclasses.
// usage: icbclass
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <cstdio>
int main() {
  @autoreleasepool {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice();
    MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
    idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch; idd.inheritBuffers = NO; idd.inheritPipelineState = NO; idd.maxKernelBufferBindCount = 1;
    id icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:4 options:MTLResourceStorageModeShared];
    for (Class c = [icb class]; c; c = class_getSuperclass(c)) {
      unsigned n = 0; Method* m = class_copyMethodList(c, &n);
      printf("%s (%u):", class_getName(c), n);
      for (unsigned i = 0; i < n; i++) printf(" %s", sel_getName(method_getName(m[i])));
      printf("\n"); free(m);
      unsigned ni = 0; Ivar* iv = class_copyIvarList(c, &ni);
      for (unsigned i = 0; i < ni; i++) printf("   ivar %s %s @%td\n", ivar_getName(iv[i]), ivar_getTypeEncoding(iv[i]), ivar_getOffset(iv[i]));
      free(iv);
    }
  }
}
