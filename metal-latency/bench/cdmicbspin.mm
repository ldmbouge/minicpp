#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <unistd.h>
// A wait inside an indirect command buffer, Metal's stream untouched: an ICB of 3 compute commands
// (public API), called by executeCommandsInBuffer between a 31-thread and a 30-thread dispatch; its
// first command's 12 words are rewritten into "conditional link to itself while go == 0" (5 words),
// a barrier, and empty barriers (60000000). The CPU sets go = 1 after a pause and times the rest.
// Each kernel adds 1 to a counter: 1 while waiting, 4 at the end.
// usage: cdmicbspin [pause ms]
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void mark(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]], uint l [[thread_index_in_threadgroup]]) {
  if (i == 0) atomic_fetch_add_explicit(&m[0], 1u, memory_order_relaxed);
  if (l == 0) atomic_fetch_add_explicit(&m[1], 1u, memory_order_relaxed);
}
)";
template <typename F> static void regions(F f)
{
    mach_vm_address_t address = 0;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t object;
        if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS) return;
        if (info.user_tag == 100 and (info.protection & VM_PROT_READ) and size >= 256 and size <= (1u << 20))
            if (f((uint32_t*)address, size / 4)) return;
        address += size;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        int const pauseMs = argc > 1 ? atoi(argv[1]) : 20;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
        pd.computeFunction = [lib newFunctionWithName:@"mark"];
        pd.supportIndirectCommandBuffers = YES;
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        id<MTLBuffer> goBuf = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        auto* go = (std::atomic<uint32_t>*)goBuf.contents;
        go->store(0);
        ((uint32_t*)mb.contents)[0] = 0;
        MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
        idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        idd.inheritBuffers = NO;
        idd.inheritPipelineState = NO;
        idd.maxKernelBufferBindCount = 1;
        id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:3 options:0];
        for (int i = 0; i < 3; i++) {
            id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:i];
            [c setComputePipelineState:ps];
            [c setKernelBuffer:mb offset:0 atIndex:0];
            [c concurrentDispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)];
        }
        id<MTLComputePipelineState> pm = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"mark"] error:&e];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:pm];
        [en setBuffer:mb offset:0 atIndex:0];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en useResource:icb usage:MTLResourceUsageRead];
        [en useResource:mb usage:MTLResourceUsageWrite];
        [en useResource:goBuf usage:MTLResourceUsageRead];
        id<MTLBuffer> ownBuf = [d newBufferWithLength:256 options:MTLResourceStorageModeShared];
        [en useResource:ownBuf usage:MTLResourceUsageRead];
        id<MTLBuffer> args = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        ((uint32_t*)args.contents)[0] = 3; ((uint32_t*)args.contents)[1] = 1; ((uint32_t*)args.contents)[2] = 1;
        [en useResource:args usage:MTLResourceUsageRead];
        [en executeCommandsInBuffer:icb withRange:NSMakeRange(0, 3)];
        [en setComputePipelineState:pm];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en endEncoding];
        // Metal's stream (read only): the call into the ICB gives the GPU address of its first command
        uint64_t target = 0;
        regions([&](uint32_t* w, size_t n) {
            if (!(w[3] == 0x40000001 and w[4] == 31 and w[7] == 31 and w[10] == 0x60000160)) return false;
            for (size_t i = 0; i < 48; i++) printf("%s%08x", i % 12 ? " " : (i ? "\n  " : "  "), w[i]);
            printf("\n");
            // a call: block type 1 with return (bit 28), not conditional, address high in bits 0-15
            for (size_t i = 11; i + 1 < n and i < 256; i++)
                if ((w[i] & 0xf8ff0000u) == 0x30000000u and (w[i] & 0xffff) != 0) { target = (uint64_t(w[i] & 0xffff) << 32) | w[i + 1]; return true; }
            return true;
        });
        // The ICB's memory: after ffffffff ffffffff, commands of 12 words (barrier slot, 10-word launch
        // with threadgroup size 27, barrier slot)
        uint32_t* cmd = nullptr;
        regions([&](uint32_t* w, size_t n) {
            for (size_t i = 0; i + 40 < n; i++)
                if (w[i] == 0xffffffff and w[i + 1] == 0xffffffff and w[i + 2] == 0x60000000 and w[i + 10] == 27 and w[i + 22] == 27 and w[i + 34] == 27) { cmd = w + i + 2; return true; }
            return false;
        });
        printf("call target %llx, ICB commands at %p\n", target, cmd);
        if (!target or !cmd) return 1;
        uint64_t const g = goBuf.gpuAddress;
        int const out = argc > 2 ? atoi(argv[2]) : 0;
        if (!out) {
            // the wait in the ICB's first command
            uint32_t c0[12] = {0x20000000u | 0x0a000000u | uint32_t(target >> 32), uint32_t(target), uint32_t(g), uint32_t(g >> 32), 0,
                               0x600fffff, 0x60000000, 0x60000000, 0x60000000, 0x60000000, 0x60000000, 0x60000000};
            memcpy(cmd, c0, sizeof(c0));
        } else {
            // out: the ICB's first command jumps to our buffer, which waits, then returns (from the
            // call Metal made into the ICB)
            uint64_t const o = ownBuf.gpuAddress;
            uint32_t* w = (uint32_t*)ownBuf.contents;
            uint32_t const own[6] = {0x20000000u | 0x0a000000u | uint32_t(o >> 32), uint32_t(o), uint32_t(g), uint32_t(g >> 32), 0, 0x600fffff};
            memcpy(w, own, sizeof(own));
            int n = 6;
            if (out == 2) {
                // a copy of the ICB's command 1 launch (its 10 words after the barrier slot), then a barrier
                memcpy(w + n, cmd + 13, 10 * 4);
                n += 10;
                w[n++] = 0x600fffff;
            }
            if (out == 3) {
                // the same launch made indirect (mode 1: word 0 bit 27; the threadgroups from args, at
                // address high, low, instead of the grid), threadgroup size kept
                uint32_t const* l = cmd + 13;
                uint64_t const a = args.gpuAddress;
                uint32_t const ind[9] = {l[0] | 0x08000000u, l[1], l[2], l[3], uint32_t(a >> 32), uint32_t(a), l[7], l[8], l[9]};
                memcpy(w + n, ind, sizeof(ind));
                n += 9;
                w[n++] = 0x600fffff;
            }
            w[n++] = 0x80000000;
            w[n++] = 0x80000000;
            uint32_t c0[12] = {0x20000000u | uint32_t(o >> 32), uint32_t(o), 0x60000000, 0x60000000, 0x60000000, 0x60000000,
                               0x60000000, 0x60000000, 0x60000000, 0x60000000, 0x60000000, 0x60000000};
            memcpy(cmd, c0, sizeof(c0));
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        [cb commit];
        uint64_t const t0 = nowNs();
        usleep(pauseMs * 1000);
        uint32_t const during = ((volatile uint32_t*)mb.contents)[0];
        long const statusDuring = cb.status;
        uint64_t const tGo = nowNs();
        go->store(1, std::memory_order_release);
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError)
            if (nowNs() - t0 > 3000000000ull) { printf("did not complete\n"); _exit(2); }
        uint64_t const tEnd = nowNs();
        printf("while waiting (%d ms): counter %u, status %ld; after go: counter %u (expected %d), status %ld%s%s, go to completed %.1f us; threadgroups run %u\n",
               pauseMs, during, statusDuring, ((uint32_t*)mb.contents)[0], out == 1 ? 2 : out >= 2 ? 3 : 4, (long)cb.status,
               cb.status == MTLCommandBufferStatusError ? " error: " : "", cb.status == MTLCommandBufferStatusError ? cb.error.localizedDescription.UTF8String : "",
               (tEnd - tGo) / 1e3, ((uint32_t*)mb.contents)[1]);
    }
}
