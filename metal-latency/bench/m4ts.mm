#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
// Prints the compute stream Metal 4 writes for: a 31-thread dispatch, writeTimestamp (precise or
// relaxed) into a timestamp counter heap, a 30-thread dispatch. Shows whether a timestamp is a
// control-stream write (no dispatch) or a helper dispatch.
// usage: m4ts [precise|relaxed] [n timestamps]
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
        if ((info.protection & VM_PROT_READ) and size <= (64u << 20)) f((uint32_t*)address, size / 4, info.user_tag);
        address += size;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        bool const precise = !(argc > 1 and !strcmp(argv[1], "relaxed"));
        int const n = argc > 2 ? atoi(argv[2]) : 1;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError* e = nil;
        id<MTL4CommandQueue> q = [d newMTL4CommandQueueWithDescriptor:[MTL4CommandQueueDescriptor new] error:&e];
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"mark"] error:&e];
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
        MTL4CounterHeapDescriptor* hd = [MTL4CounterHeapDescriptor new];
        hd.type = MTL4CounterHeapTypeTimestamp;
        hd.count = 8;
        id<MTL4CounterHeap> heap = [d newCounterHeapWithDescriptor:hd error:&e];
        if (!heap) { printf("heap: %s\n", e.localizedDescription.UTF8String); return 1; }
        printf("heap %s, timestamp frequency %llu\n", [[(id)heap description] UTF8String], [d queryTimestampFrequency]);
        id<MTLResidencySet> rs = [d newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&e];
        [rs addAllocation:mb];
        [rs commit];
        [q addResidencySet:rs];
        MTL4ArgumentTableDescriptor* td = [MTL4ArgumentTableDescriptor new];
        td.maxBufferBindCount = 1;
        id<MTL4ArgumentTable> table = [d newArgumentTableWithDescriptor:td error:&e];
        [table setAddress:mb.gpuAddress atIndex:0];
        id<MTL4CommandAllocator> alloc = [d newCommandAllocator];
        id<MTL4CommandBuffer> cb = [d newCommandBuffer];
        [cb beginCommandBufferWithAllocator:alloc];
        id<MTL4ComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setArgumentTable:table];
        [en setComputePipelineState:ps];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        if (getenv("VIS")) {
            int const vis = atoi(getenv("VIS"));
            int const after = getenv("AFTER") ? atoi(getenv("AFTER")) : MTLStageDispatch, before = getenv("BEFORE") ? atoi(getenv("BEFORE")) : MTLStageDispatch;
            [en barrierAfterEncoderStages:(MTLStages)after beforeEncoderStages:(MTLStages)before visibilityOptions:(MTL4VisibilityOptions)vis];
        } else for (int i = 0; i < n; i++)
            [en writeTimestampWithGranularity:precise ? MTL4TimestampGranularityPrecise : MTL4TimestampGranularityRelaxed intoHeap:heap atIndex:i];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en endEncoding];
        [cb endCommandBuffer];
        id<MTLSharedEvent> fin = [d newSharedEvent];
        id<MTL4CommandBuffer> list[1] = {cb};
        [q commit:list count:1];
        [q signalEvent:fin value:1];
        while (fin.signaledValue < 1) usleep(100);
        NSData* ts = [heap resolveCounterRange:NSMakeRange(0, n)];
        for (int i = 0; i < n and ts; i++) printf("timestamp %d: %llu\n", i, ((uint64_t const*)ts.bytes)[i]);
        printf("mark %u\n", *(uint32_t*)mb.contents);
        // the stream: a launch with grid and threadgroup 31, up to the 30-thread launch
        regions([&](uint32_t* w, size_t nw, unsigned tag) {
            std::vector<uint32_t> c(nw);
            mach_vm_size_t got = 0;
            if (mach_vm_read_overwrite(mach_task_self(), (mach_vm_address_t)w, nw * 4, (mach_vm_address_t)c.data(), &got) != KERN_SUCCESS) return;
            for (size_t i = 4; i + 6 < nw; i++)
                if (c[i] == 31 and c[i + 1] == 1 and c[i + 2] == 1 and c[i + 3] == 31 and c[i + 4] == 1 and c[i + 5] == 1 and (c[i - 4] >> 29) == 0) {
                    printf("tag %u at %p+%zx:\n", tag, w, (i - 4) * 4);
                    for (size_t k = i - 4; k < std::min(nw, i + 120); k++) {
                        printf(" %08x", c[k]);
                        if ((k - (i - 4)) % 8 == 7) printf("\n");
                        if (k > i + 6 and c[k] == 30 and c[k + 1] == 1 and c[k + 2] == 1 and c[k + 3] == 30) { printf(" <- 30\n"); break; }
                    }
                    printf("\n");
                }
        });
    }
}
