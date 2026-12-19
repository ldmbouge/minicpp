// Looks for the driver's record of a stream segment's GPU address: encodes enough dispatches for two
// segments (the link from the first gives the second's GPU address), then searches memory for 64-bit
// words equal to each segment's CPU address and dumps the words around them.
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstring>
#include <vector>
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) m[0] += 1; })";
template <typename F> static void regions(F f)
{
    mach_vm_address_t addr = 0;
    std::vector<uint64_t> w;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t obj;
        if (mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &cnt, &obj) != KERN_SUCCESS) break;
        if ((info.protection & VM_PROT_READ) and size <= (64ull << 20)) {
            w.resize(size / 8);
            mach_vm_size_t got = 0;
            if (mach_vm_read_overwrite(mach_task_self(), addr, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS) f(addr, info.user_tag, w.data(), got / 8);
        }
        addr += size;
    }
}
int main()
{
    @autoreleasepool {
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
        id<MTLBuffer> buf = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:ps];
        [en setBuffer:buf offset:0 atIndex:0];
        for (int i = 0; i < 800; i++) [en dispatchThreadgroups:MTLSizeMake(0x1000 + i, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
        [en endEncoding];
        std::vector<uint64_t> seg;  // CPU addresses of tag 100 regions holding a launch of grid 0x1000 * 32
        uint64_t linkVA = 0;
        regions([&](uint64_t a, unsigned tag, uint64_t const* w, size_t n) {
            uint32_t const* v = (uint32_t const*)w;
            if (n > 4 and v[1] == 0x01000040 and v[3] == 0x40000001) {
                seg.push_back(a);
                printf("segment %llx tag %u grid %x\n", a, tag, v[4] / 32 - 0x1000);
                for (size_t i = 0; i + 1 < n * 2; i++)
                    if ((v[i] >> 29) == 1 and v[i - 1] == 0x60000160) { linkVA = ((uint64_t)(v[i] & 0xffff) << 32) | v[i + 1]; printf("  link at +%zx to %llx\n", i * 4, linkVA); }
            }
        });
        for (uint64_t s : seg) {
            regions([&](uint64_t a, unsigned tag, uint64_t const* w, size_t n) {
                for (size_t i = 0; i < n; i++)
                    if (w[i] == s or w[i] == linkVA) {
                        printf("%llx found at %llx (tag %u):", w[i], a + i * 8, tag);
                        for (size_t j = i >= 6 ? i - 6 : 0; j < i + 8 and j < n; j++) printf(" %llx", w[j]);
                        printf("\n");
                    }
            });
        }
        [cb commit];
        [cb waitUntilCompleted];
        printf("m[0] %u\n", ((uint32_t*)buf.contents)[0]);
    }
}
