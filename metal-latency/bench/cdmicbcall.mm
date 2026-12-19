#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <unistd.h>
// Per-constraint commands built once with public API, chosen at run time by a value in memory.
// An ICB of 1 + K compute commands (public API): command 0 becomes a jump to a buffer of ours;
// command k (1..K) marks its own counter (setKernelBuffer at offset 16 k) and is made callable on
// its own (a Stream Return in the two barrier slots after it). Our buffer: conditional link to
// itself while go == 0; barrier; for each k "if sel != k jump over the call; call command k"; barrier;
// Stream Return (back to Metal's stream after executeCommandsInBuffer). The CPU writes sel, then go.
// usage: cdmicbcall <sel 1..K> [K]
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void mark(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_add_explicit(&m[0], 1u, memory_order_relaxed); }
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
        int const sel = argc > 1 ? atoi(argv[1]) : 2;
        int const K = argc > 2 ? atoi(argv[2]) : 4;
        bool const late = argc > 3 and !strcmp(argv[3], "late");  // command sel encoded after the commit
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
        pd.computeFunction = [lib newFunctionWithName:@"mark"];
        pd.supportIndirectCommandBuffers = YES;
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
        MTLResourceOptions const shared = MTLResourceStorageModeShared;
        id<MTLBuffer> mb = [d newBufferWithLength:4096 options:shared];
        id<MTLBuffer> ctl = [d newBufferWithLength:256 options:shared];  // word 0: go; word 16: sel
        id<MTLBuffer> ownBuf = [d newBufferWithLength:4096 options:shared];
        memset(mb.contents, 0, 4096);
        memset(ctl.contents, 0, 256);
        auto* go = (std::atomic<uint32_t>*)ctl.contents;
        auto* selWord = go + 16;
        MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
        idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        idd.inheritBuffers = NO;
        idd.inheritPipelineState = NO;
        idd.maxKernelBufferBindCount = 1;
        id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:1 + K options:0];
        for (int k = 0; k <= K; k++) {
            id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:k];
            [c setComputePipelineState:ps];
            [c setKernelBuffer:mb offset:late ? 0 : 16 * k atIndex:0];
            [c concurrentDispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)];
        }
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en useResource:icb usage:MTLResourceUsageRead];
        [en useResource:mb usage:MTLResourceUsageWrite];
        [en useResource:ctl usage:MTLResourceUsageRead];
        [en useResource:ownBuf usage:MTLResourceUsageRead];
        [en executeCommandsInBuffer:icb withRange:NSMakeRange(0, 1 + K)];
        [en endEncoding];
        // The ICB's memory (after ffffffff ffffffff: commands of 12 words), and its GPU address: the call
        // in Metal's stream (read only) whose target's page offset is the commands' one
        uint32_t* cmd = nullptr;
        regions([&](uint32_t* w, size_t n) {
            for (size_t i = 0; i + 12 * (K + 1) + 2 < n; i++)
                if (w[i] == 0xffffffff and w[i + 1] == 0xffffffff and w[i + 2] == 0x60000000 and w[i + 10] == 27 and w[i + 22] == 27) { cmd = w + i + 2; return true; }
            return false;
        });
        uint64_t target = 0;
        regions([&](uint32_t* w, size_t n) {
            for (size_t i = 0; i + 1 < n and i < 512; i++)
                if ((w[i] & 0xf8ff0000u) == 0x30000000u and (w[i] & 0xffff) != 0 and cmd and (w[i + 1] & 0x3fff) == (uint64_t(cmd) & 0x3fff)) {
                    target = (uint64_t(w[i] & 0xffff) << 32) | w[i + 1];
                    return true;
                }
            return false;
        });
        printf("ICB commands at %p, GPU %llx\n", cmd, target);
        if (!cmd or !target) return 1;
        uint64_t const o = ownBuf.gpuAddress, g = ctl.gpuAddress, s = g + 64;
        uint32_t* w = (uint32_t*)ownBuf.contents;
        int n = 0;
        auto link = [&](uint32_t flags, uint64_t to) { w[n++] = 0x20000000u | flags | uint32_t(to >> 32); w[n++] = uint32_t(to); };
        // spin while go == 0
        link(0x0a000000u, o);
        w[n++] = uint32_t(g); w[n++] = uint32_t(g >> 32); w[n++] = 0;
        w[n++] = 0x600fffff;
        for (int k = 1; k <= K; k++) {
            uint64_t const after = o + (n + 7) * 4;  // past this conditional link (5 words) and the call (2)
            link(0x0d000000u, after);  // NOTEQUAL: sel != k -> jump over the call
            w[n++] = uint32_t(s); w[n++] = uint32_t(s >> 32); w[n++] = uint32_t(k);
            link(0x10000000u, target + 48 * k + 4);  // call command k, at its launch (its first slot may hold the return of k - 1)
        }
        w[n++] = 0x600fffff;
        w[n++] = 0x80000000; w[n++] = 0x80000000;
        // command k callable alone: a return in the two barrier slots after it (the last one has it)
        for (int k = 1; k < K; k++) { cmd[12 * k + 11] = 0x80000000; cmd[12 * k + 12] = 0x80000000; }
        // command 0: a jump to our buffer
        uint32_t c0[2] = {0x20000000u | uint32_t(o >> 32), uint32_t(o)};
        for (int i = 2; i < 12; i++) cmd[i] = 0x60000000;
        memcpy(cmd, c0, sizeof(c0));
        std::atomic_thread_fence(std::memory_order_seq_cst);
        [cb commit];
        usleep(20000);
        if (late) {
            // while the GPU waits: command sel re-encoded with public API, bound to its own counter;
            // then the returns again (the slots may have been rewritten)
            id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:sel];
            [c setComputePipelineState:ps];
            [c setKernelBuffer:mb offset:16 * sel atIndex:0];
            [c concurrentDispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)];
            printf("command %d after re-encoding:", sel);
            for (int i = 0; i < 14; i++) printf(" %08x", cmd[12 * sel + i]);
            printf("\n");
            for (int k = 1; k < K; k++) { cmd[12 * k + 11] = 0x80000000; cmd[12 * k + 12] = 0x80000000; }
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
        selWord->store(uint32_t(sel), std::memory_order_relaxed);
        uint64_t const t0 = nowNs();
        go->store(1, std::memory_order_release);
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError)
            if (nowNs() - t0 > 3000000000ull) { printf("did not complete\n"); _exit(2); }
        printf("sel %d: status %ld%s%s; counters:", sel, (long)cb.status, cb.status == MTLCommandBufferStatusError ? " error: " : "",
               cb.status == MTLCommandBufferStatusError ? cb.error.localizedDescription.UTF8String : "");
        for (int k = 0; k <= K; k++) printf(" %u", ((uint32_t*)mb.contents)[4 * k]);
        printf("\n");
    }
}
