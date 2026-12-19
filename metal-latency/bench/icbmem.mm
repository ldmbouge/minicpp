// Prints the memory of an indirect command buffer of 3 dispatches, from the driver's private getter
// privateICBuffer (and the ivar _buffer): header, ffffffff ffffffff, 12-word commands.
// usage: icbmem
#import <Metal/Metal.h>
#include <cstdio>
#include <algorithm>
#include <initializer_list>
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void mark(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_add_explicit(&m[0], 1u, memory_order_relaxed); }
)";
int main() {
  @autoreleasepool {
    id<MTLDevice> d = MTLCreateSystemDefaultDevice(); NSError* e = nil;
    id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
    MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
    pd.computeFunction = [lib newFunctionWithName:@"mark"]; pd.supportIndirectCommandBuffers = YES;
    id<MTLComputePipelineState> ps = [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
    id<MTLBuffer> mb = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
    MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
    idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch; idd.inheritBuffers = NO; idd.inheritPipelineState = NO; idd.maxKernelBufferBindCount = 1;
    id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:3 options:MTLResourceStorageModeShared];
    for (int i = 0; i < 3; i++) { id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:i];
      [c setComputePipelineState:ps]; [c setKernelBuffer:mb offset:0 atIndex:0];
      [c concurrentDispatchThreadgroups:MTLSizeMake(5 + i, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)]; }
    id<MTLBuffer> pb = [(id)icb performSelector:@selector(privateICBuffer)];
    id<MTLBuffer> ab = [(id)icb valueForKey:@"_buffer"];
    for (id<MTLBuffer> b : {pb, ab}) {
      if (!b) { printf("nil\n"); continue; }
      printf("%s length %lu gpu %llx contents %p storage %lu\n", [[(id)b className] UTF8String], (unsigned long)b.length, b.gpuAddress, b.contents, (unsigned long)b.storageMode);
      uint32_t const* w = (uint32_t const*)b.contents;
      if (w) for (unsigned i = 0; i < 64u; i++) { printf(" %08x", w[i]); if (i % 12 == 11) printf("\n"); }
      printf("\n");
    }
    printf("icb gpuAddress via resource: %llx\n", (unsigned long long)[[(id)icb valueForKey:@"gpuAddress"] unsignedLongLongValue]);
  }
}
