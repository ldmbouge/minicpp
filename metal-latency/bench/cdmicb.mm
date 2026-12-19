#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
// Prints the compute stream Metal writes (public API only, nothing patched) for: a 31-thread
// dispatch, then executeCommandsInBuffer on an indirect command buffer of compute dispatches, with
// the range given directly (mode 0) or read by the GPU from a buffer (mode 1), then a 30-thread
// dispatch. Shows how Metal itself uses links, calls and conditions.
// usage: cdmicb <mode 0|1> [commands in the ICB]
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void mark(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) atomic_fetch_add_explicit(&m[0], 1u, memory_order_relaxed); }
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
// Every stream segment the driver recorded: (CPU address, GPU address), from its records (CPU
// address, 0x8000, 0x8000, flags, GPU address, 0x8000) in malloc memory (bench/cdmva.mm).
#include <vector>
#include <string>
#include <utility>
static std::vector<std::pair<uint64_t, uint64_t>> segments()
{
    std::vector<std::pair<uint64_t, uint64_t>> out;
    mach_vm_address_t address = 0;
    std::vector<uint64_t> w;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t object;
        if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS)
            break;
        if ((info.protection & VM_PROT_READ) and info.user_tag >= 1 and info.user_tag <= 11 and size <= (64ull << 20)) {
            w.resize(size / 8);
            mach_vm_size_t got = 0;
            if (mach_vm_read_overwrite(mach_task_self(), address, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS)
                for (size_t i = 0; i + 5 < got / 8; i++)
                    if (w[i + 1] == 0x8000 and w[i + 2] == 0x8000 and w[i + 5] == 0x8000 and (w[i + 4] >> 40) == 1 and w[i] > 0x100000000ull)
                        out.push_back({w[i], w[i + 4]});
        }
        address += size;
    }
    return out;
}
// Reads n words at a GPU address of a recorded segment, or returns false.
static bool readGpu(uint64_t gpu, uint32_t* w, int n, std::vector<std::pair<uint64_t, uint64_t>> const& segs)
{
    for (auto [cpu, g] : segs)
        if (gpu >= g and gpu + n * 4 <= g + 0x8000) {
            mach_vm_size_t got = 0;
            return mach_vm_read_overwrite(mach_task_self(), cpu + (gpu - g), n * 4, (mach_vm_address_t)w, &got) == KERN_SUCCESS;
        }
    return false;
}
// Walks the CDM blocks from a GPU address (Mesa cmdbuf.xml lengths; launch: 4 words, then the grid
// (3) or the indirect address (2), then the threadgroup size (3) unless mode 2), following links.
static void walk(uint64_t pc, std::vector<std::pair<uint64_t, uint64_t>> const& segs, int depth = 0)
{
    std::string pad(depth * 4 + 2, ' ');
    for (int steps = 0; steps < 64; steps++) {
        uint32_t w[16];
        if (!readGpu(pc, w, 16, segs)) { printf("%s%llx: not in a recorded segment\n", pad.c_str(), pc); return; }
        uint32_t const t = w[0] >> 29;
        printf("%s%llx:", pad.c_str(), pc);
        if (t == 0 and !(w[0] == 0 and w[1] == 0 and w[2] == 0)) {
            int const mode = (w[0] >> 27) & 3;
            int const len = 4 + (mode == 0 ? 3 : 2) + (mode == 2 ? 0 : 3);
            for (int k = 0; k < len; k++) printf(" %08x", w[k]);
            printf("  launch mode %d\n", mode);
            pc += len * 4;
        } else if (w[0] == 0 and w[1] == 0 and w[2] == 0) { printf(" zeros, stop\n"); return; }
        else if (t == 3) {
            printf(" %08x  barrier\n", w[0]);
            pc += 4;
        } else if (t == 1) {
            bool const call = w[0] >> 28 & 1, cond = w[0] >> 27 & 1;
            uint64_t const target = (uint64_t(w[0] & 0xffff) << 32) | w[1];
            int const len = cond ? 5 : 2;
            for (int k = 0; k < len; k++) printf(" %08x", w[k]);
            printf("  %s%s to %llx\n", call ? "call" : "jump", cond ? " (conditional)" : "", target);
            if (depth < 4 and (call or !cond)) walk(target, segs, depth + 1);
            if (!call and !cond) return;
            pc += len * 4;
        } else if (t == 2) { printf(" %08x %08x  terminate\n", w[0], w[1]); return; }
        else if (t == 4) { printf(" %08x %08x  return\n", w[0], w[1]); return; }
        else { printf(" %08x  block type %u (unknown), stop\n", w[0], t); return; }
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        int const mode = argc > 1 ? atoi(argv[1]) : 1;
        int const nCmd = argc > 2 ? atoi(argv[2]) : 2;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
        pd.computeFunction = [lib newFunctionWithName:@"mark"];
        pd.supportIndirectCommandBuffers = YES;
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
        if (!ps) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        MTLIndirectCommandBufferDescriptor* id_ = [MTLIndirectCommandBufferDescriptor new];
        id_.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        id_.inheritBuffers = NO;
        id_.inheritPipelineState = NO;
        id_.maxKernelBufferBindCount = 1;
        id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:id_ maxCommandCount:nCmd options:0];
        for (int i = 0; i < nCmd; i++) {
            id<MTLIndirectComputeCommand> c = [icb indirectComputeCommandAtIndex:i];
            [c setComputePipelineState:ps];
            [c setKernelBuffer:mb offset:0 atIndex:0];
            [c concurrentDispatchThreadgroups:MTLSizeMake(1 + i, 1, 1) threadsPerThreadgroup:MTLSizeMake(27, 1, 1)];
            if (getenv("ICB_BARRIER") and i > 0) [c setBarrier];
        }
        id<MTLBuffer> range = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        ((uint32_t*)range.contents)[0] = 0;
        ((uint32_t*)range.contents)[1] = nCmd;
        printf("ICB gpuResourceID %llx, range buffer %llx, mark buffer %llx\n", icb.gpuResourceID._impl, range.gpuAddress, mb.gpuAddress);
        id<MTLComputePipelineState> pm = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"mark"] error:&e];
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:pm];
        [en setBuffer:mb offset:0 atIndex:0];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en useResource:icb usage:MTLResourceUsageRead];
        [en useResource:mb usage:MTLResourceUsageWrite];
        if (mode == 1)
            [en executeCommandsInBuffer:icb indirectBuffer:range indirectBufferOffset:0];
        else
            [en executeCommandsInBuffer:icb withRange:NSMakeRange(0, nCmd)];
        [en setComputePipelineState:pm];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en endEncoding];
        uint32_t* s = findStream();
        if (!s) { printf("stream not found\n"); return 1; }
        // up to the 30-thread dispatch's barrier and the terminate after it
        int end = 0;
        for (int i = 11; i < 2000; i++)
            if (s[i] == 0x40000001 and s[i + 1] == 30 and s[i + 4] == 30) { end = i + 9; break; }
        for (int i = 0; i < (end ? end : 64); i++) {
            printf("%3d: %08x", i, s[i]);
            uint32_t const t = s[i] >> 29;
            if (t == 1) printf("  <- link%s%s hi %02x lo %08x", (s[i] >> 28 & 1) ? " (with return)" : "", (s[i] >> 27 & 1) ? " (conditional)" : "", s[i] & 0xff, s[i + 1]);
            if (t == 3) printf("  <- barrier?");
            if (t == 2) printf("  <- terminate?");
            if (t == 4) printf("  <- return?");
            printf("\n");
        }
        auto const segs = segments();
        printf("%zu recorded segments; walking from the stream's start:\n", segs.size());
        uint64_t start = 0;
        for (auto [cpu, g] : segs) if (cpu == (uint64_t)s) start = g;
        if (start) walk(start, segs);
        // the words Metal's helpers may rewrite, before and after the GPU runs
        uint32_t before[24], after[24];
        readGpu(start + 0x2c, before, 24, segs);
        [cb commit];
        [cb waitUntilCompleted];
        readGpu(start + 0x2c, after, 24, segs);
        printf("main stream from %llx, before -> after the run:\n", start + 0x2c);
        for (int k = 0; k < 24; k++) printf("  %llx: %08x -> %08x%s\n", start + 0x2c + k * 4, before[k], after[k], before[k] != after[k] ? "  changed" : "");
        printf("walk after the run:\n");
        walk(start, segs);
        // Where is the ICB's memory? Look in every readable region of the process for its commands'
        // threadgroup size (27, 1, 1) after a launch word 3 (40000001).
        {
            mach_vm_address_t address = 0;
            std::vector<uint32_t> w;
            for (;;) {
                mach_vm_size_t size = 0;
                vm_region_extended_info_data_t info;
                mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
                mach_port_t object;
                if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS) break;
                if ((info.protection & VM_PROT_READ) and size <= (64ull << 20)) {
                    w.resize(size / 4);
                    mach_vm_size_t got = 0;
                    if (mach_vm_read_overwrite(mach_task_self(), address, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS)
                        for (size_t i = 8; i + 8 < got / 4; i++)
                            if (w[i] == 27 and w[i + 1] == 1 and w[i + 2] == 1) {
                                printf("27,1,1 at %llx (region %llx tag %u size %llx, offset %zx):", address + i * 4, address, info.user_tag, size, i * 4);
                                for (int k = -8; k < 8; k++) printf(" %08x", w[i + k]);
                                printf("\n");
                                static bool dumped = false;
                                if (!dumped and info.user_tag == 100) {
                                    dumped = true;
                                    printf("region %llx, first 64 words:\n", address);
                                    for (int k = 0; k < 64; k++) printf("%s%08x", k % 8 ? " " : (k ? "\n  " : "  "), w[k]);
                                    printf("\n");
                                }
                            }
                }
                address += size;
            }
        }
        printf("status %ld, marks %u (expected %d)\n", (long)cb.status, ((uint32_t*)mb.contents)[0], 2 + nCmd);
    }
}
