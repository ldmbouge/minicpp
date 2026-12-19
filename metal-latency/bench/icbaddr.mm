#import <Metal/Metal.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
// What public API tells about an indirect command buffer's memory: the words Metal writes into an
// argument buffer for it (MTLArgumentEncoder setIndirectCommandBuffer), and what a kernel given the
// ICB as `command_buffer` reads as raw words. Compared with the address Metal calls (cdmicb).
// usage: icbaddr [commands]
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
struct Holder { command_buffer cb; };
kernel void peek(device Holder const& h [[buffer(0)]], device uint* out [[buffer(1)]], uint i [[thread_position_in_grid]]) {
  device uint const* raw = reinterpret_cast<device uint const*>(&h);
  if (i < 8) out[i] = raw[i];
}
kernel void mark(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_add_explicit(&m[0], 1u, memory_order_relaxed); }
)";
int main(int argc, char** argv)
{
    @autoreleasepool {
        int const nCmd = argc > 1 ? atoi(argv[1]) : 2;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLFunction> peek = [lib newFunctionWithName:@"peek"];
        id<MTLComputePipelineState> psPeek = [d newComputePipelineStateWithFunction:peek error:&e];
        MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
        pd.computeFunction = [lib newFunctionWithName:@"mark"];
        pd.supportIndirectCommandBuffers = YES;
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
        idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        idd.inheritBuffers = NO;
        idd.inheritPipelineState = NO;
        idd.maxKernelBufferBindCount = 1;
        id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:nCmd options:MTLResourceStorageModeShared];
        for (int i = 0; i < nCmd; i++) {
            id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:i];
            [c setComputePipelineState:ps];
            [c setKernelBuffer:mb offset:0 atIndex:0];
            [c concurrentDispatchThreadgroups:MTLSizeMake(1 + i, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)];
        }
        printf("ICB size %lu, gpuResourceID %llx, mark buffer %llx\n", (unsigned long)icb.size, icb.gpuResourceID._impl, mb.gpuAddress);
        id<MTLArgumentEncoder> ae = [peek newArgumentEncoderWithBufferIndex:0];
        id<MTLBuffer> ab = [d newBufferWithLength:std::max<NSUInteger>(64, ae.encodedLength) options:MTLResourceStorageModeShared];
        [ae setArgumentBuffer:ab offset:0];
        [ae setIndirectCommandBuffer:icb atIndex:0];
        printf("argument buffer (%lu bytes):", (unsigned long)ae.encodedLength);
        for (NSUInteger i = 0; i < ae.encodedLength / 4; i++) printf(" %08x", ((uint32_t*)ab.contents)[i]);
        printf("\n");
        // also with the resource ID written by hand (Metal 3 bindless): what the kernel reads
        id<MTLBuffer> out = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:psPeek];
        [en setBuffer:ab offset:0 atIndex:0];
        [en setBuffer:out offset:0 atIndex:1];
        [en useResource:icb usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        [en dispatchThreads:MTLSizeMake(8, 1, 1) threadsPerThreadgroup:MTLSizeMake(8, 1, 1)];
        [en executeCommandsInBuffer:icb withRange:NSMakeRange(0, nCmd)];
        [en endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        printf("kernel read:");
        for (int i = 0; i < 8; i++) printf(" %08x", ((uint32_t*)out.contents)[i]);
        printf("\nmark %u, status %ld\n", *(uint32_t*)mb.contents, (long)cb.status);
    }
}
