// What public Metal barriers put in the compute stream: encodes a 31-thread dispatch, the chosen
// barrier, then a 30-thread and a 29-thread dispatch, and prints the stream (block type in the top 3
// bits: 0 launch, 1 link, 2 terminate, 3 barrier). The interesting bit is 4 of a barrier (0x10):
// it writes the GPU caches back to memory (see cdmloop.mm).
// usage: cdmbar <variant>
//   classic: none, buffers, textures, rt, all, resources, concurrent, concurrent-buffers, encoders,
//            fence, event
//   Metal 4: m4-none, m4-encoder-none, m4-encoder-device, m4-encoder-alias, m4-encoder-both,
//            m4-stages-device, m4-stages-alias, m4-queue-device, m4-queue-alias, m4-encoders,
//            m4-wait, m4-signal (private encodeWaitForEvent:value: / encodeSignalEvent:value: between encoders)
#import <Metal/Metal.h>
#include <objc/message.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void tiny(uint i [[thread_position_in_grid]], uint l [[thread_index_in_threadgroup]]) {})";
static bool dumpStream()
{
    mach_vm_address_t addr = 0;
    std::vector<uint32_t> w;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_extended_info_data_t info;
        mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
        mach_port_t obj;
        if (mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &cnt, &obj) != KERN_SUCCESS) return false;
        if ((info.protection & VM_PROT_READ) and size <= (64ull << 20)) {
            w.resize(size / 4);
            mach_vm_size_t got = 0;
            if (mach_vm_read_overwrite(mach_task_self(), addr, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS) {
                size_t n = got / 4;
                for (size_t i = 0; i + 7 < n; i++) {
                    if (w[i] == 0x40000001 and w[i + 1] == 31 and w[i + 2] == 1 and w[i + 3] == 1 and w[i + 4] == 31 and w[i + 5] == 1 and w[i + 6] == 1) {
                        size_t start = i >= 3 ? i - 3 : 0;
                        printf("stream at %llx (tag %u):\n", (unsigned long long)(addr + start * 4), info.user_tag);
                        // print until the 29-thread dispatch's barrier
                        size_t end = std::min(n, start + 200);
                        for (size_t j = start; j < end; j++) {
                            uint32_t t = w[j] >> 29;
                            bool mark = (t == 3 and (w[j] & 0x1fffffff) < 0x100000) or (t == 2 and w[j] == 0x40000000);
                            printf(mark ? " [%08x]" : " %08x", w[j]);
                            if (j >= start + 4 and w[j - 3] == 29 and w[j - 6] == 29) { printf("\n"); return true; }
                        }
                        printf(" ...\n");
                        return true;
                    }
                }
            }
        }
        addr += size;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        std::string v = argc > 1 ? argv[1] : "none";
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"tiny"] error:&e];
        auto size = [](int n) { return MTLSizeMake(n, 1, 1); };
        if (v.rfind("m4-", 0) != 0) {
            id<MTLCommandQueue> q = [d newCommandQueue];
            id<MTLBuffer> buf = [d newBufferWithLength:64 options:MTLResourceStorageModeShared];
            id<MTLCommandBuffer> cb = [q commandBuffer];
            bool concurrent = v.rfind("concurrent", 0) == 0;
            id<MTLComputeCommandEncoder> en = concurrent ? [cb computeCommandEncoderWithDispatchType:MTLDispatchTypeConcurrent] : [cb computeCommandEncoder];
            [en setComputePipelineState:ps];
            [en dispatchThreads:size(31) threadsPerThreadgroup:size(31)];
            if (v == "buffers" or v == "concurrent-buffers") [en memoryBarrierWithScope:MTLBarrierScopeBuffers];
            else if (v == "textures") [en memoryBarrierWithScope:MTLBarrierScopeTextures];
            else if (v == "rt") [en memoryBarrierWithScope:MTLBarrierScopeRenderTargets];
            else if (v == "all") [en memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures | MTLBarrierScopeRenderTargets];
            else if (v == "resources") { id<MTLResource> r[1] = {buf}; [en memoryBarrierWithResources:r count:1]; }
            else if (v == "encoders" or v == "fence" or v == "event") {
                id<MTLFence> fence = v == "fence" ? [d newFence] : nil;
                if (fence) [en updateFence:fence];
                [en endEncoding];
                if (v == "event") [cb encodeSignalEvent:[d newSharedEvent] value:1];
                en = [cb computeCommandEncoder];
                [en setComputePipelineState:ps];
                if (fence) [en waitForFence:fence];
            }
            [en dispatchThreads:size(30) threadsPerThreadgroup:size(30)];
            [en dispatchThreads:size(29) threadsPerThreadgroup:size(29)];
            [en endEncoding];
            if (!dumpStream()) printf("stream not found\n");
            [cb commit];
            [cb waitUntilCompleted];
        } else {
            id<MTL4CommandQueue> q = [d newMTL4CommandQueueWithDescriptor:[MTL4CommandQueueDescriptor new] error:&e];
            id<MTL4CommandAllocator> alloc = [d newCommandAllocator];
            id<MTL4CommandBuffer> cb = [d newCommandBuffer];
            [cb beginCommandBufferWithAllocator:alloc];
            id<MTL4ComputeCommandEncoder> en = [cb computeCommandEncoder];
            [en setComputePipelineState:ps];
            [en dispatchThreads:size(31) threadsPerThreadgroup:size(31)];
            MTL4VisibilityOptions vis = MTL4VisibilityOptionNone;
            if (v.find("device") != std::string::npos) vis = MTL4VisibilityOptionDevice;
            if (v.find("alias") != std::string::npos) vis = MTL4VisibilityOptionResourceAlias;
            if (v.find("both") != std::string::npos) vis = MTL4VisibilityOptionDevice | MTL4VisibilityOptionResourceAlias;
            if (v.rfind("m4-encoder-", 0) == 0) [en barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch visibilityOptions:vis];
            else if (v.rfind("m4-stages-", 0) == 0) [en barrierAfterStages:MTLStageDispatch beforeQueueStages:MTLStageDispatch visibilityOptions:vis];
            else if (v.rfind("m4-queue-", 0) == 0) [en barrierAfterQueueStages:MTLStageDispatch beforeStages:MTLStageDispatch visibilityOptions:vis];
            else if (v == "m4-encoders") { [en endEncoding]; en = [cb computeCommandEncoder]; [en setComputePipelineState:ps]; }
            else if (v == "m4-wait" or v == "m4-signal") {
                // private: -[_MTL4CommandBuffer encodeWaitForEvent:value:] / encodeSignalEvent:value:, between two encoders
                [en endEncoding];
                id<MTLSharedEvent> ev = [d newSharedEvent];
                SEL sel = sel_registerName(v == "m4-wait" ? "encodeWaitForEvent:value:" : "encodeSignalEvent:value:");
                ((void (*)(id, SEL, id, uint64_t))objc_msgSend)(cb, sel, ev, 0);
                en = [cb computeCommandEncoder];
                [en setComputePipelineState:ps];
            }
            [en dispatchThreads:size(30) threadsPerThreadgroup:size(30)];
            [en dispatchThreads:size(29) threadsPerThreadgroup:size(29)];
            [en endEncoding];
            [cb endCommandBuffer];
            if (!dumpStream()) printf("stream not found\n");
            (void)q;
        }
    }
}
