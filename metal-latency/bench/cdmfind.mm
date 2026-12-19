// Finds the compute data master (CDM) control stream that Metal writes for a compute encoder: encodes
// dispatches with distinctive threadgroup counts, then, before commit, scans this process's readable
// memory for their sizes and dumps the words around each hit.
// usage: cdmfind N [barrier] [after]   (N dispatches; barrier: a buffer memory barrier after each;
//        after: scan again after completion)
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstring>
#include <vector>
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void k(device uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) m[0] += 1; })";
static void dump(uint32_t const* w, size_t n, mach_vm_address_t base)
{
    for (size_t i = 0; i < n; i += 8) {
        printf("  %llx:", (unsigned long long)(base + i * 4));
        for (size_t j = i; j < i + 8 and j < n; j++) printf(" %08x", w[j]);
        printf("\n");
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        int N = atoi(argv[1]);
        bool barrier = false, after = false;
        for (int a = 2; a < argc; a++) { if (!strcmp(argv[a], "barrier")) barrier = true; if (!strcmp(argv[a], "after")) after = true; }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
        id<MTLBuffer> buf = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        printf("buffer gpuAddress %llx contents %p\n", buf.gpuAddress, buf.contents);
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:ps];
        [en setBuffer:buf offset:0 atIndex:0];
        for (int i = 0; i < N; i++) {
            [en dispatchThreadgroups:MTLSizeMake(0x1000 + i, 1, 1) threadsPerThreadgroup:MTLSizeMake(32, 1, 1)];
            if (barrier) [en memoryBarrierWithScope:MTLBarrierScopeBuffers];
        }
        [en endEncoding];
        auto scan = [&] {
            mach_vm_address_t addr = 0;
            std::vector<uint32_t> w;
            for (;;) {
                mach_vm_size_t size = 0;
                vm_region_extended_info_data_t info;
                mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
                mach_port_t obj;
                if (mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &cnt, &obj) != KERN_SUCCESS) break;
                if ((info.protection & VM_PROT_READ) and size <= (64ull << 20)) {
                    w.resize(size / 4);
                    mach_vm_size_t got = 0;
                    if (mach_vm_read_overwrite(mach_task_self(), addr, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS) {
                        size_t n = got / 4;
                        // launch: ... X 1 1 32 1 1 with X = (0x1000 + i) * 32
                        long first = -1, last = -1; int cntL = 0;
                        for (size_t i = 3; i + 5 < n; i++)
                            if (w[i] >= 0x1000 * 32 and w[i] < (0x1000 + (uint32_t)N) * 32 and w[i] % 32 == 0 and w[i + 1] == 1 and w[i + 2] == 1 and w[i + 3] == 32 and w[i + 4] == 1 and w[i + 5] == 1) {
                                if (first < 0) first = i; last = i; cntL++;
                            }
                        if (cntL > 0) {
                            printf("region %llx size %llx tag %u: %d launches, first grid %x at +%lx, last grid %x at +%lx\n", (unsigned long long)addr, (unsigned long long)size,
                                   info.user_tag, cntL, w[first] / 32 - 0x1000, (first - 3) * 4, w[last] / 32 - 0x1000, (last - 3) * 4);
                            size_t b = first >= 11 ? first - 11 : 0;
                            printf(" start:\n"); dump(w.data() + b, 16, addr + b * 4);
                            size_t t = last + 6;
                            printf(" end:\n"); dump(w.data() + t, std::min<size_t>(24, n - t), addr + t * 4);
                        }
                    }
                }
                addr += size;
            }
        };
        scan();
        [cb commit];
        [cb waitUntilCompleted];
        if (after) { printf("after completion:\n"); scan(); }
        printf("m[0] %u\n", ((uint32_t*)buf.contents)[0]);
    }
}
