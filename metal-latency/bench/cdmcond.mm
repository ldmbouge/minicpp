#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <atomic>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
// Probes a conditional Stream Link in the CDM (compute) stream. PowerVR's VDM Stream Link has
// compare_present (bit 27), compare_mode (bits 24-26), compare_data (bits 8-23) and, with
// compare_present, two more words (Mesa src/imagination/csbgen/rogue/vdm.xml); Mesa's AGX
// cmdbuf.xml says the AGX link may have the same. Our stream (a buffer of ours, Metal's stream
// linking to it):
//   0: link word 0 = 20000000 | flags | target hi, word 1 = target lo, words 2-3 (layout below)
//   4: dispatch A (mark 1), barrier, terminate
//   X: dispatch B (mark 2), barrier, terminate
// and prints which mark ran (0: none, so the command failed or did nothing).
// usage: cdmcond <flags hex> <value> [word...]
//   flags: OR'ed into link word 0 (e.g. 08000000 compare present, mode << 24, data << 8)
//   value: the 32-bit word at the predicate address (the word after it is 0)
//   words: the link's extra words after word 1, each plo / phi (the predicate address's low / high
//   word), plo+4, z (0), or a hex value; dispatch A follows them
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void markA(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_or_explicit(&m[0], 1u, memory_order_relaxed); }
kernel void markB(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_or_explicit(&m[0], 2u, memory_order_relaxed); }
)";
static uint32_t* findStream()
{
    mach_vm_address_t address = 0;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t object;
        if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS)
            return nullptr;
        if (info.user_tag == 100 and (info.protection & VM_PROT_READ) and size >= 256) {
            uint32_t w[11];
            mach_vm_size_t got = 0;
            if (mach_vm_read_overwrite(mach_task_self(), address, sizeof(w), (mach_vm_address_t)w, &got) == KERN_SUCCESS
                and w[3] == 0x40000001 and w[4] == 31 and w[7] == 31 and w[10] == 0x60000160)
                return (uint32_t*)address;
        }
        address += size;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        if (argc < 3) { printf("usage: cdmcond <flags hex> <value> [word...]\n"); return 1; }
        uint32_t const flags = (uint32_t)strtoul(argv[1], nullptr, 16);
        uint32_t const value = (uint32_t)strtoul(argv[2], nullptr, 0);
        int const extra = argc - 3;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        id<MTLComputePipelineState> pa = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"markA"] error:&e];
        id<MTLComputePipelineState> pb = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"markB"] error:&e];
        MTLResourceOptions shared = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> pred = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> own = [d newBufferWithLength:1024 options:shared];
        id<MTLResidencySet> rs = [d newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&e];
        for (id<MTLBuffer> x : {mb, pred, own}) [rs addAllocation:x];
        [rs commit];
        [q addResidencySet:rs];
        ((uint32_t*)mb.contents)[0] = 0;
        ((uint32_t*)pred.contents)[0] = value;
        if (getenv("PRED_HI")) ((uint32_t*)pred.contents)[1] = (uint32_t)strtoul(getenv("PRED_HI"), nullptr, 0);
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:pa];
        [en setBuffer:mb offset:0 atIndex:0];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en setComputePipelineState:pb];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en endEncoding];
        uint32_t* seg = findStream();
        if (!seg) { printf("stream not found\n"); return 1; }
        int b[2], nb = 0;
        for (int i = 0; i < 48 and nb < 2; i++) if (seg[i] == 0x60000160) b[nb++] = i;
        if (nb < 2 or seg[b[0] + 5] != 30) { printf("unexpected layout\n"); return 1; }
        uint32_t* w = (uint32_t*)own.contents;
        uint64_t const base = own.gpuAddress, p = pred.gpuAddress;
        int const lenA = b[0] + 1, lenB = b[1] - b[0];
        int const A = 2 + extra, X = 64;
        memcpy(w + A, seg, lenA * 4);
        w[A + lenA] = 0x40000000; w[A + lenA + 1] = 0;
        memcpy(w + X, seg + b[0] + 1, lenB * 4);
        w[X + lenB] = 0x40000000; w[X + lenB + 1] = 0;
        uint64_t const target = base + X * 4;
        w[0] = 0x20000000u | flags | uint32_t(target >> 32);
        w[1] = uint32_t(target);
        for (int k = 0; k < extra; k++) {
            char const* a = argv[3 + k];
            w[2 + k] = !strcmp(a, "plo") ? uint32_t(p) : !strcmp(a, "phi") ? uint32_t(p >> 32) : !strcmp(a, "plo+4") ? uint32_t(p + 4)
                     : !strcmp(a, "z") ? 0u : (uint32_t)strtoul(a, nullptr, 16);
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        seg[1] = uint32_t(base);
        seg[0] = 0x20000000u | uint32_t(base >> 32);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        [cb commit];
        uint64_t t0 = nowNs();
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError)
            if (nowNs() - t0 > 2000000000ull) { printf("flags %08x value %u: hung\n", flags, value); fflush(stdout); _exit(2); }
        printf("flags %08x value %u words %d: mark %u%s%s\n", flags, value, extra, ((uint32_t*)mb.contents)[0],
               cb.status == MTLCommandBufferStatusError ? " error: " : "",
               cb.status == MTLCommandBufferStatusError ? cb.error.localizedDescription.UTF8String : "");
        return 0;
    }
}
