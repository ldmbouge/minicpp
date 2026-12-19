// The GPU relaunching a check kernel by itself, which sizes an indirect work dispatch: a patched
// compute stream (see cdmloop.mm) runs, again and again with no firmware step,
//   check (1 thread)   on a new go (m[0] != m[2]): grid = m[1] threadgroups, m[2] = go; else grid = 0
//   work (indirect)    the grid the check kernel wrote; out[i] = f(go, i), `iters` steps per thread
//   done (1 thread)    m[3] = m[2]
//   link back to check
// with the barrier after each set to `bar` (default 60000170, the one that writes the GPU caches back).
// usage: cdmind G [rtt<N>] [iters<N>] [bar<hex>] [idle1] [dump] [hold<ms>]
//   G: threadgroups of 64 threads per go; rtt: round trips (default 2000); iters: work per thread;
//   idle1: an idle grid of 1 threadgroup instead of 0; dump: print the stream and exit before commit;
//   hold: how long the loop idles before the round trips (default 100 ms)
// m[0] go (CPU), m[1] grid (CPU), m[2] last go taken (GPU), m[3] done (GPU), m[4] check launches (GPU),
// m[5] work threadgroups run (GPU)
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <vector>
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
struct P { uint idle; uint iters; };
kernel void check(device atomic_uint* m [[buffer(0)]], device uint* args [[buffer(1)]], constant P& p [[buffer(2)]],
                  uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  atomic_fetch_add_explicit(&m[4], 1, memory_order_relaxed);
  uint go = atomic_load_explicit(&m[0], memory_order_relaxed);
  uint last = atomic_load_explicit(&m[2], memory_order_relaxed);
  if (go != last) {
    args[0] = atomic_load_explicit(&m[1], memory_order_relaxed);
    atomic_store_explicit(&m[2], go, memory_order_relaxed);
  } else {
    args[0] = p.idle;
  }
  args[1] = 1;
  args[2] = 1;
}
kernel void work(device atomic_uint* m [[buffer(0)]], device uint* out [[buffer(1)]], constant P& p [[buffer(2)]],
                 uint i [[thread_position_in_grid]], uint lid [[thread_index_in_threadgroup]]) {
  uint go = atomic_load_explicit(&m[2], memory_order_relaxed);
  uint x = go * 2654435761u + i;
  for (uint k = 0; k < p.iters; k++) x = x * 1664525u + 1013904223u;
  out[i] = x;
  if (lid == 0) atomic_fetch_add_explicit(&m[5], 1, memory_order_relaxed);
}
kernel void done(device atomic_uint* m [[buffer(0)]], uint i [[thread_position_in_grid]], uint n [[threads_per_grid]]) {
  if (i == 0 && n == 30) atomic_store_explicit(&m[3], atomic_load_explicit(&m[2], memory_order_relaxed), memory_order_relaxed);
})";
struct P { uint32_t idle, iters; };
static uint32_t expect(uint32_t go, uint32_t i, uint32_t iters)
{
    uint32_t x = go * 2654435761u + i;
    for (uint32_t k = 0; k < iters; k++) x = x * 1664525u + 1013904223u;
    return x;
}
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
            if (mach_vm_read_overwrite(mach_task_self(), addr, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS)
                if (f(addr, info.user_tag, w.data(), got / 8)) return;
        }
        addr += size;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        if (argc < 2) { printf("usage: cdmind G [rtt<N>] [iters<N>] [bar<hex>] [idle1] [dump]\n"); return 1; }
        uint32_t G = (uint32_t)atol(argv[1]);
        int rtt = 2000;
        uint32_t bar = 0x60000170, iters = 0, idle = 0;
        bool dumpOnly = false;
        int holdMs = 100;
        for (int a = 2; a < argc; a++) {
            if (!strncmp(argv[a], "rtt", 3)) rtt = atoi(argv[a] + 3);
            else if (!strncmp(argv[a], "iters", 5)) iters = (uint32_t)atol(argv[a] + 5);
            else if (!strncmp(argv[a], "bar", 3)) bar = (uint32_t)strtoul(argv[a] + 3, nullptr, 16);
            else if (!strcmp(argv[a], "idle1")) idle = 1;
            else if (!strcmp(argv[a], "dump")) dumpOnly = true;
            else if (!strncmp(argv[a], "hold", 4)) holdMs = atoi(argv[a] + 4);
        }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLComputePipelineState> psCheck = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"check"] error:&e];
        id<MTLComputePipelineState> psWork = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"work"] error:&e];
        id<MTLComputePipelineState> psDone = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"done"] error:&e];
        MTLResourceOptions shared = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        id<MTLBuffer> mb = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> args = [d newBufferWithLength:64 options:shared];
        id<MTLBuffer> out = [d newBufferWithLength:std::max<size_t>(64, (size_t)G * 64 * 4) options:shared];
        auto* m = (std::atomic<uint32_t>*)mb.contents;
        for (int i = 0; i < 16; i++) m[i] = 0;
        uint32_t* argsw = (uint32_t*)args.contents;
        argsw[0] = idle; argsw[1] = 1; argsw[2] = 1;
        uint32_t* outw = (uint32_t*)out.contents;
        P p{idle, iters};
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setBytes:&p length:sizeof p atIndex:2];
        [en setComputePipelineState:psCheck];
        [en setBuffer:mb offset:0 atIndex:0];
        [en setBuffer:args offset:0 atIndex:1];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en setComputePipelineState:psWork];
        [en setBuffer:out offset:0 atIndex:1];
        [en dispatchThreadgroupsWithIndirectBuffer:args indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        [en setComputePipelineState:psDone];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en dispatchThreads:MTLSizeMake(29, 1, 1) threadsPerThreadgroup:MTLSizeMake(29, 1, 1)];  // replaced by the link
        [en endEncoding];
        uint32_t* seg = nullptr;
        regions([&](uint64_t a, unsigned, uint64_t const* w, size_t n) {
            uint32_t const* v = (uint32_t const*)w;
            if (n >= 8 and (v[1] >> 24) == 1 and v[3] == 0x40000001 and v[4] == 31 and v[7] == 31 and v[10] == 0x60000160) { seg = (uint32_t*)a; return true; }
            return false;
        });
        if (!seg) {
            regions([&](uint64_t a, unsigned tag, uint64_t const* w, size_t n) {
                uint32_t const* v = (uint32_t const*)w;
                for (size_t i = 0; i + 6 < n * 2; i++)
                    if (v[i] == 31 and v[i + 1] == 1 and v[i + 2] == 1 and v[i + 3] == 31 and v[i + 4] == 1 and v[i + 5] == 1) {
                        printf("candidate %llx+%zx tag %u:", a, i * 4, tag);
                        for (size_t j = i >= 8 ? i - 8 : 0; j < i + 48 and j < n * 2; j++) printf(" %08x", v[j]);
                        printf("\n");
                    }
                return false;
            });
            printf("stream not found\n");
            return 1;
        }
        // barriers: the words 60000160 after the check, work and done dispatches; the sentinel starts after the third
        std::vector<int> b;
        for (int i = 0; i < 128 and b.size() < 4; i++) if (seg[i] == 0x60000160) b.push_back(i);
        printf("stream %p, args buffer GPU %llx:", seg, args.gpuAddress);
        for (int i = 0; i < (b.size() == 4 ? b[3] + 1 : 64); i++) printf("%s%08x", (i && std::find(b.begin(), b.end(), i - 1) != b.end()) ? " | " : " ", seg[i]);
        printf("\n");
        if (b.size() != 4 or seg[b[1] + 5] != 30 or seg[b[3] - 6] != 29) { printf("unexpected layout (barriers at"); for (int x : b) printf(" %d", x); printf(")\n"); return 1; }
        if (dumpOnly) return 0;
        uint64_t va = 0;
        regions([&](uint64_t a, unsigned, uint64_t const* w, size_t n) {
            for (size_t i = 0; i + 5 < n; i++)
                if (w[i] == (uint64_t)seg and w[i + 1] == 0x8000 and w[i + 2] == 0x8000 and (w[i + 4] >> 40) == 1 and w[i + 5] == 0x8000) { va = w[i + 4]; return true; }
            return false;
        });
        if (!va) { printf("GPU address of the stream not found\n"); return 1; }
        int link = b[2] + 1;
        seg[b[0]] = seg[b[1]] = seg[b[2]] = bar;
        seg[link + 1] = (uint32_t)va;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        seg[link] = 0x20000000u | (uint32_t)(va >> 32);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        auto stop = [&] {
            seg[link] = 0x40000000u;  // terminate: one word, so the stream reader never sees half a change
            std::atomic_thread_fence(std::memory_order_seq_cst);
        };
        auto watchdog = [&](uint64_t t0, char const* what) {
            if (nowNs() - t0 > 3000000000ull) {
                printf("%s: not done after 3 s: m %u %u %u %u %u %u, args %u; exiting\n", what, m[0].load(), m[1].load(), m[2].load(), m[3].load(), m[4].load(), m[5].load(), argsw[0]);
                _exit(2);
            }
        };
        [cb commit];
        uint64_t t0 = nowNs();
        while (m[4].load() == 0) { watchdog(t0, "first check launch"); }
        uint64_t w0 = nowNs();
        uint32_t c0 = m[4].load();
        while (nowNs() - w0 < (uint64_t)holdMs * 1000000ull) usleep(1000);
        uint32_t c1 = m[4].load();
        printf("idle: %.3f us per loop (check, empty work, done), %u work threadgroups run while idle\n", holdMs * 1000.0 / (c1 - c0), m[5].load());
        std::vector<double> rt;
        int bad = 0, lost = 0;
        uint32_t tg0 = m[5].load();
        for (uint32_t k = 1; k <= (uint32_t)rtt; k++) {
            uint64_t a = nowNs();
            m[1].store(G, std::memory_order_relaxed);
            m[0].store(k, std::memory_order_release);
            while (m[3].load(std::memory_order_acquire) != k)
                if (nowNs() - a > 10000000ull) { lost++; break; }
            rt.push_back((nowNs() - a) / 1e3);
            if (G > 0 and (outw[0] != expect(k, 0, iters) or outw[G * 64 - 1] != expect(k, G * 64 - 1, iters) or outw[(k * 7919u) % (G * 64)] != expect(k, (k * 7919u) % (G * 64), iters))) bad++;
            if (lost > 3) break;
            uint64_t g = nowNs();
            while (nowNs() - g < 20000) {}
        }
        uint32_t tgRun = m[5].load() - tg0;
        stop();
        t0 = nowNs();
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError) watchdog(t0, "stop");
        if (cb.status == MTLCommandBufferStatusError) printf("error: %s\n", cb.error.description.UTF8String);
        std::sort(rt.begin(), rt.end());
        printf("G %u iters %u: round trips %zu lost %d wrong results %d: min %.2f p10 %.2f median %.2f p90 %.2f p99 %.2f max %.1f us; work threadgroups %u (expected %llu)\n",
               G, iters, rt.size(), lost, bad, rt[0], rt[rt.size() / 10], rt[rt.size() / 2], rt[rt.size() * 9 / 10], rt[rt.size() * 99 / 100], rt.back(), tgRun,
               (unsigned long long)G * rt.size());
    }
}
