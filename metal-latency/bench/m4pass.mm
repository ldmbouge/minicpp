// The GPU loop with public Metal 4 API only, no patching: one command buffer holds K passes of
//   check (1 thread: on a new go, grid = m[1] threadgroups, else 0) | work (indirect) | done (m[3] = go)
// each followed by an encoder barrier with MTL4VisibilityOptionResourceAlias, which Metal encodes as
// a barrier that also writes the GPU caches back (600201fe, see cdmbar.mm). The CPU does round trips
// while the GPU goes through the passes.
// usage: m4pass K G [vis<0|1|2|3>] [iters<N>] [input] [vary] [tptg<N>]   (vis: the visibility options, default 2 =
//   ResourceAlias; input: the work reads its input, written by the CPU before each go, with plain loads;
//   vary: a different grid for each go (1 to G threadgroups); tptg: threads per threadgroup, default 64)
// m[0] go (CPU), m[1] grid (CPU), m[2] last go taken, m[3] done, m[4] passes, m[5] work threadgroups
#import <Metal/Metal.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
kernel void check(device atomic_uint* m [[buffer(0)]], device uint* args [[buffer(1)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  atomic_fetch_add_explicit(&m[4], 1, memory_order_relaxed);
  uint go = atomic_load_explicit(&m[0], memory_order_relaxed);
  if (go != atomic_load_explicit(&m[2], memory_order_relaxed)) {
    args[0] = atomic_load_explicit(&m[1], memory_order_relaxed);
    atomic_store_explicit(&m[2], go, memory_order_relaxed);
  } else args[0] = 0;
  args[1] = 1; args[2] = 1;
}
kernel void work(device atomic_uint* m [[buffer(0)]], device uint* out [[buffer(2)]], constant uint& iters [[buffer(3)]],
                 device uint const* in [[buffer(4)]],
                 uint g [[threadgroup_position_in_grid]], uint n [[threads_per_threadgroup]], uint l [[thread_index_in_threadgroup]]) {
  uint i = g * n + l;
  uint go = atomic_load_explicit(&m[2], memory_order_relaxed);
  uint x = in[0] == 0xffffffffu ? go * 2654435761u + i : in[i];  // input from the CPU (plain loads), unless off
  for (uint k = 0; k < (iters & 0xffffffu); k++) x = x * 1664525u + 1013904223u;
  if (iters >> 31) atomic_fetch_max_explicit((device atomic_uint*)&out[i & 15], x, memory_order_relaxed);  // contended atomics
  else out[i] = x;
  if (l == 0) atomic_fetch_add_explicit(&m[5], 1, memory_order_relaxed);
  if (i == 0) {
    // m[8]: set to 1 by the GPU here, reset to 0 by the CPU before each go; m[9]: what this launch saw
    atomic_store_explicit(&m[9], atomic_load_explicit(&m[8], memory_order_relaxed), memory_order_relaxed);
    atomic_store_explicit(&m[8], 1, memory_order_relaxed);
  }
}
kernel void done(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]]) {
  if (i == 0) atomic_store_explicit(&m[3], atomic_load_explicit(&m[2], memory_order_relaxed), memory_order_relaxed);
})";
static uint32_t expect(uint32_t go, uint32_t i, uint32_t iters)
{
    uint32_t x = go * 2654435761u + i;
    for (uint32_t k = 0; k < (iters & 0xffffffu); k++) x = x * 1664525u + 1013904223u;
    return x;
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        if (argc < 3) { printf("usage: m4pass K G [vis<0-3>] [iters<N>]\n"); return 1; }
        uint32_t K = (uint32_t)atol(argv[1]), G = (uint32_t)atol(argv[2]), iters = 0;
        bool cpuInput = false, vary = false, atomics = false;
        uint32_t tptg = 64;
        MTL4VisibilityOptions vis = MTL4VisibilityOptionResourceAlias;
        for (int a = 3; a < argc; a++) {
            if (!strncmp(argv[a], "vis", 3)) vis = (MTL4VisibilityOptions)atoi(argv[a] + 3);
            else if (!strncmp(argv[a], "iters", 5)) iters = (uint32_t)atol(argv[a] + 5);
            else if (!strcmp(argv[a], "input")) cpuInput = true;
            else if (!strcmp(argv[a], "vary")) vary = true;
            else if (!strcmp(argv[a], "atomic")) atomics = true;
            else if (!strncmp(argv[a], "tptg", 4)) tptg = (uint32_t)atoi(argv[a] + 4);
        }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        NSError* e = nil;
        id<MTL4CommandQueue> q = [d newMTL4CommandQueueWithDescriptor:[MTL4CommandQueueDescriptor new] error:&e];
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLComputePipelineState> psCheck = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"check"] error:&e];
        id<MTLComputePipelineState> psWork = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"work"] error:&e];
        id<MTLComputePipelineState> psDone = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"done"] error:&e];
        MTLResourceOptions shared = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> args = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> out = [d newBufferWithLength:std::max<size_t>(64, (size_t)G * 64 * 4) options:shared];
        id<MTLBuffer> it = [d newBufferWithLength:16 options:shared];
        id<MTLBuffer> in = [d newBufferWithLength:std::max<size_t>(64, (size_t)G * 64 * 4) options:shared];
        uint32_t* inw = (uint32_t*)in.contents;
        inw[0] = cpuInput ? 0 : 0xffffffffu;
        *(uint32_t*)it.contents = iters | (atomics ? 0x80000000u : 0);
        auto* m = (std::atomic<uint32_t>*)mb.contents;
        for (int i = 0; i < 16; i++) m[i] = 0;
        uint32_t* argsw = (uint32_t*)args.contents;
        argsw[0] = 0; argsw[1] = 1; argsw[2] = 1;
        uint32_t* outw = (uint32_t*)out.contents;
        id<MTLResidencySet> rs = [d newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&e];
        for (id<MTLBuffer> b : {mb, args, out, it, in}) [rs addAllocation:b];
        [rs commit];
        [q addResidencySet:rs];
        MTL4ArgumentTableDescriptor* td = [MTL4ArgumentTableDescriptor new];
        td.maxBufferBindCount = 5;
        id<MTL4ArgumentTable> table = [d newArgumentTableWithDescriptor:td error:&e];
        [table setAddress:mb.gpuAddress atIndex:0];
        [table setAddress:args.gpuAddress atIndex:1];
        [table setAddress:out.gpuAddress atIndex:2];
        [table setAddress:it.gpuAddress atIndex:3];
        [table setAddress:in.gpuAddress atIndex:4];
        id<MTL4CommandAllocator> alloc = [d newCommandAllocator];
        id<MTL4CommandBuffer> cb = [d newCommandBuffer];
        uint64_t e0 = nowNs();
        [cb beginCommandBufferWithAllocator:alloc];
        id<MTL4ComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setArgumentTable:table];
        auto barrier = [&] { [en barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch visibilityOptions:vis]; };
        for (uint32_t k = 0; k < K; k++) {
            [en setComputePipelineState:psCheck];
            [en dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            barrier();
            [en setComputePipelineState:psWork];
            [en dispatchThreadgroupsWithIndirectBuffer:args.gpuAddress threadsPerThreadgroup:MTLSizeMake(tptg, 1, 1)];
            barrier();
            [en setComputePipelineState:psDone];
            [en dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            barrier();
        }
        [en endEncoding];
        [cb endCommandBuffer];
        double encodeUs = (nowNs() - e0) / 1e3;
        id<MTLSharedEvent> fin = [d newSharedEvent];
        __block NSError* err = nil;
        MTL4CommitOptions* co = [MTL4CommitOptions new];
        [co addFeedbackHandler:^(id<MTL4CommitFeedback> fb) { err = fb.error; }];
        id<MTL4CommandBuffer> list[1] = {cb};
        uint64_t t0 = nowNs();
        [q commit:list count:1 options:co];
        [q signalEvent:fin value:1];
        while (m[4].load() == 0) if (nowNs() - t0 > 3000000000ull) { printf("no pass after 3 s\n"); return 1; }
        double startUs = (nowNs() - t0) / 1e3;
        std::vector<double> rt;
        int bad = 0, lost = 0, early = 0, staleFlag = 0;
        uint32_t tg0 = m[5].load(), tgPrev = tg0;
        for (uint32_t k = 1; fin.signaledValue < 1; k++) {
            uint64_t a = nowNs();
            if (cpuInput) for (uint32_t i = 0; i < G * tptg; i++) inw[i] = k * 2654435761u + i;
            m[8].store(0, std::memory_order_relaxed);
            if (atomics) for (int j = 0; j < 16; j++) outw[j] = 0;
            std::atomic_thread_fence(std::memory_order_seq_cst);
            uint32_t Gk = vary ? 1 + (k * 37u) % G : G;
            m[1].store(Gk, std::memory_order_relaxed);
            m[0].store(k, std::memory_order_release);
            bool ok = true;
            while (m[3].load(std::memory_order_acquire) != k) {
                if (fin.signaledValue >= 1 or nowNs() - a > 10000000ull) { ok = false; break; }
            }
            if (!ok) { lost++; break; }
            rt.push_back((nowNs() - a) / 1e3);
            bool wrong = false;
            if (atomics) {
                uint32_t want[16] = {};
                for (uint32_t i = 0; i < Gk * tptg; i++) want[i & 15] = std::max(want[i & 15], expect(k, i, iters));
                for (int j = 0; j < 16; j++) if (outw[j] != want[j]) wrong = true;
                if (wrong) {
                    int nb = 0; for (int j = 0; j < 16; j++) nb += outw[j] != want[j];
                    uint64_t w0 = nowNs(); while (nowNs() - w0 < 5000000) {}
                    int later = 0; for (int j = 0; j < 16; j++) later += outw[j] != want[j];
                    if (bad < 5) printf("  go %u (%u groups): %d of 16 wrong, 5 ms later %d\n", k, Gk, nb, later);
                }
            } else
            for (uint32_t i = 0; i < Gk * tptg; i++) if (outw[i] != expect(k, i, iters)) { wrong = true; break; }
            uint32_t tgNow = m[5].load(std::memory_order_acquire);
            if (tgNow - tgPrev != Gk) { early++; if (early <= 3) printf("  go %u: done seen with %u of %u threadgroups counted\n", k, tgNow - tgPrev, Gk); }
            tgPrev = tgNow;
            if (wrong) bad++;
            if (m[9].load() != 0) { staleFlag++; }
            uint64_t g = nowNs();
            while (nowNs() - g < 20000) {}
        }
        while (fin.signaledValue < 1) {}
        double runUs = (nowNs() - t0) / 1e3;
        if (err) printf("error: %s\n", err.localizedDescription.UTF8String);
        uint32_t passes = m[4].load();
        printf("K %u G %u vis %lu: encode %.0f us (%.2f us/pass), first pass %.0f us after commit, %u passes in %.0f us (%.2f us/pass)\n",
               K, G, (unsigned long)vis, encodeUs, encodeUs / K, startUs, passes, runUs - startUs, (runUs - startUs) / passes);
        if (rt.empty()) { printf("no round trip (lost %d)\n", lost); return 0; }
        std::sort(rt.begin(), rt.end());
        printf("  done before the work's threadgroups were all counted: %d; GPU saw its own old flag, not the CPU's reset: %d\n", early, staleFlag);
        printf("  round trips %zu (unfinished at the end %d), wrong %d: min %.2f p10 %.2f median %.2f p90 %.2f p99 %.2f max %.1f us; work threadgroups %u (expected %llu)\n",
               rt.size(), lost, bad, rt[0], rt[rt.size() / 10], rt[rt.size() / 2], rt[rt.size() * 9 / 10], rt[rt.size() * 99 / 100], rt.back(),
               m[5].load() - tg0, vary ? 0ull : (unsigned long long)G * (rt.size() + lost));
    }
}
