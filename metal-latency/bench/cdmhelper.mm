// When does Metal add its helper dispatch before an indirect dispatch? Encodes a 31-thread dispatch,
// an indirect dispatch of the chosen kernel, a 30-thread and a 29-thread dispatch (the GPU loop's
// layout), and prints the dispatches it finds in the compute stream (the helper is an extra one).
// usage: cdmhelper <file.metal> <kernel> <threads per threadgroup> [multiple] [maxtg<N>] [untracked] [bytes] [func]
//   multiple: threadGroupSizeIsMultipleOfThreadExecutionWidth; maxtg: maxTotalThreadsPerThreadgroup;
//   untracked: the indirect arguments' buffer untracked; bytes: setBytes before the first dispatch;
//   func: the pipeline from newComputePipelineStateWithFunction
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
static const char* helperSrc = R"(#include <metal_stdlib>
using namespace metal;
kernel void tiny(device uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) { if (i == 0) m[0] += 1; })";
int main(int argc, char** argv)
{
    @autoreleasepool {
        if (argc < 4) { printf("usage: cdmhelper <file.metal> <kernel> <tptg> [multiple] [maxtg<N>]\n"); return 1; }
        bool multiple = false, untracked = false, bytes = false, func = false;
        int maxtg = 0;
        for (int a = 4; a < argc; a++) {
            if (!strcmp(argv[a], "multiple")) multiple = true;
            else if (!strncmp(argv[a], "maxtg", 5)) maxtg = atoi(argv[a] + 5);
            else if (!strcmp(argv[a], "untracked")) untracked = true;
            else if (!strcmp(argv[a], "bytes")) bytes = true;
            else if (!strcmp(argv[a], "func")) func = true;
        }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        NSString* src = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[1]] encoding:NSUTF8StringEncoding error:&e];
        id<MTLLibrary> lib = [d newLibraryWithSource:src options:nil error:&e];
        id<MTLLibrary> tinyLib = [d newLibraryWithSource:[NSString stringWithUTF8String:helperSrc] options:nil error:&e];
        if (!lib or !tinyLib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
        pd.computeFunction = [lib newFunctionWithName:[NSString stringWithUTF8String:argv[2]]];
        pd.threadGroupSizeIsMultipleOfThreadExecutionWidth = multiple;
        if (maxtg) pd.maxTotalThreadsPerThreadgroup = maxtg;
        id<MTLComputePipelineState> work = func ? [d newComputePipelineStateWithFunction:pd.computeFunction error:&e]
                                                : [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:&e];
        id<MTLComputePipelineState> tiny = [d newComputePipelineStateWithFunction:[tinyLib newFunctionWithName:@"tiny"] error:&e];
        if (!work or !tiny) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        printf("%s: threadExecutionWidth %lu, maxTotalThreadsPerThreadgroup %lu, staticThreadgroupMemory %lu\n", argv[2],
               (unsigned long)work.threadExecutionWidth, (unsigned long)work.maxTotalThreadsPerThreadgroup, (unsigned long)work.staticThreadgroupMemoryLength);
        id<MTLBuffer> buf = [d newBufferWithLength:4096 options:MTLResourceStorageModeShared];
        id<MTLBuffer> args = [d newBufferWithLength:64 options:untracked ? MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked : MTLResourceStorageModeShared];
        ((uint32_t*)args.contents)[0] = 0; ((uint32_t*)args.contents)[1] = 1; ((uint32_t*)args.contents)[2] = 1;
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        uint32_t pb[2] = {0, 0};
        if (bytes) [en setBytes:pb length:sizeof pb atIndex:2];
        [en setComputePipelineState:tiny];
        [en setBuffer:buf offset:0 atIndex:0];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en setComputePipelineState:work];
        for (int i = 0; i < 6; i++) [en setBuffer:buf offset:0 atIndex:i];
        NSUInteger tptg = (NSUInteger)atoi(argv[3]);
        [en dispatchThreadgroupsWithIndirectBuffer:args indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(tptg, 1, 1)];
        [en setComputePipelineState:tiny];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en dispatchThreads:MTLSizeMake(29, 1, 1) threadsPerThreadgroup:MTLSizeMake(29, 1, 1)];
        [en endEncoding];
        mach_vm_address_t addr = 0;
        bool found = false;
        std::vector<uint32_t> w;
        for (; !found;) {
            mach_vm_size_t size = 0;
            vm_region_extended_info_data_t info;
            mach_msg_type_number_t cnt = VM_REGION_EXTENDED_INFO_COUNT;
            mach_port_t obj;
            if (mach_vm_region(mach_task_self(), &addr, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &cnt, &obj) != KERN_SUCCESS) break;
            if (info.user_tag == 100 and (info.protection & VM_PROT_READ)) {
                w.resize(size / 4);
                mach_vm_size_t got = 0;
                if (mach_vm_read_overwrite(mach_task_self(), addr, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS and w[3] == 0x40000001 and w[4] == 31 and w[7] == 31) {
                    found = true;
                    int first = 0, nb = 0;
                    for (int i = 0; i < 256; i++) {
                        if (w[i] == 0x60000160) {
                            printf("  dispatch %d:", nb++);
                            for (int j = first; j <= i; j++) printf(" %08x", w[j]);
                            printf("\n");
                            bool last = w[first + 4] == 29;
                            first = i + 1;
                            if (last) break;
                        }
                    }
                    printf("%d dispatches: %s\n", nb, nb == 4 ? "no helper" : "helper");
                }
            }
            addr += size;
        }
        if (!found) printf("stream not found\n");
        [cb commit];
        [cb waitUntilCompleted];
    }
}
