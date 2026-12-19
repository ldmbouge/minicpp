// The GPU relaunching a kernel by itself: patches Metal's compute data master (CDM) control stream so
// that it jumps back to its start after the first dispatch, so the kernel is launched again and again
// with no firmware step. Each launch counts itself (m[1]) and reads m[0]; when m[0] != 0 or the count
// reaches the limit, it rewrites the jump as the word Metal had there, the stream then runs a second
// dispatch (29 threads, sets m[4]) and ends.
// usage: cdmloop loop LIMIT [stop_ms] [bar<hex>] [cpustop]   patched stream; the CPU sets m[0] after stop_ms
//        (default 200); bar: the barrier word after launch 1; cpustop: the CPU also turns the jump into a terminate
//        cdmloop seq K                             K dispatches in one encoder, no patching
// rtt<N>: before stopping, N round trips (the CPU writes k to m[0] and spins until m[2] is k).
// m[0] CPU value (0xffffffff: stop), m[1] launches, m[2] m[0] as last seen, m[3] count when it stopped, m[4] second dispatch ran
// Stream layout (M4, macOS 27.2): per dispatch <00000000 or 00800000> 01000040 <pipeline> 40000001 <grid x3>
// <threadgroup x3> 60000160; commit writes 40000000 (terminate) after the last one; a full 32 KB
// segment ends with a link 20000000|va>>32, va & 0xffffffff.
#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <algorithm>
#include <vector>
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
struct P { device atomic_uint* stream; uint limit; uint linkIndex; uint restore; };
kernel void k(device atomic_uint* m [[buffer(0)]], constant P& p [[buffer(1)]], uint i [[thread_position_in_grid]],
              uint n [[threads_per_grid]]) {
  if (i != 0) return;
  if (n == 29) { atomic_store_explicit(&m[4], 1, memory_order_relaxed); return; }
  uint it = atomic_fetch_add_explicit(&m[1], 1, memory_order_relaxed) + 1;
  uint s = atomic_load_explicit(&m[0], memory_order_relaxed);
  atomic_store_explicit(&m[2], s, memory_order_relaxed);
  if ((s == 0xffffffffu || it >= p.limit) && p.stream) {
    if (atomic_load_explicit(&m[3], memory_order_relaxed) == 0) atomic_store_explicit(&m[3], it, memory_order_relaxed);
    atomic_store_explicit(&p.stream[p.linkIndex], p.restore, memory_order_relaxed);
  }
})";
struct P { uint64_t stream; uint32_t limit, linkIndex, restore, pad; };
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
        if (argc < 3) { printf("usage: cdmloop loop LIMIT [stop_ms] [bar<hex>] | cdmloop seq K\n"); return 1; }
        bool loop = !strcmp(argv[1], "loop");
        uint32_t limit = (uint32_t)atol(argv[2]);
        int stopMs = 200;
        uint32_t bar = 0;
        bool cpuStop = false;
        int rtt = 0;
        for (int a = 3; a < argc; a++) {
            if (!strcmp(argv[a], "cpustop")) cpuStop = true;
            else if (!strncmp(argv[a], "rtt", 3)) rtt = atoi(argv[a] + 3);
            else if (!strncmp(argv[a], "bar", 3)) bar = (uint32_t)strtoul(argv[a] + 3, nullptr, 16);
            else stopMs = atoi(argv[a]);
        }
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLComputePipelineState> ps = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&e];
        id<MTLBuffer> buf = [d newBufferWithLength:64 options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
        auto* m = (std::atomic<uint32_t>*)buf.contents;
        for (int i = 0; i < 16; i++) m[i] = 0;
        id<MTLBuffer> pbuf = [d newBufferWithLength:sizeof(P) options:MTLResourceStorageModeShared];
        P* p = (P*)pbuf.contents;
        *p = P{0, limit, 0, 0, 0};
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:ps];
        [en setBuffer:buf offset:0 atIndex:0];
        [en setBuffer:pbuf offset:0 atIndex:1];
        uint32_t K = loop ? 1 : limit;
        for (uint32_t i = 0; i < K; i++) [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        if (loop) [en dispatchThreads:MTLSizeMake(29, 1, 1) threadsPerThreadgroup:MTLSizeMake(29, 1, 1)];
        [en endEncoding];
        uint32_t* seg = nullptr;
        uint32_t restore = 0;
        if (loop) {
            // the segment: 00000000 01000040 <pipeline> 40000001 31 1 1 31 1 1 60000160 00000000 01000040 ... 29
            regions([&](uint64_t a, unsigned, uint64_t const* w, size_t n) {
                uint32_t const* v = (uint32_t const*)w;
                if (n >= 4 and v[1] == 0x01000040 and v[3] == 0x40000001 and v[4] == 31 and v[7] == 31 and v[10] == 0x60000160
                    and v[11] == v[0] and v[12] == 0x01000040 and v[15] == 29) { seg = (uint32_t*)a; return true; }
                return false;
            });
            if (!seg) {
                regions([&](uint64_t a, unsigned tag, uint64_t const* w, size_t n) {
                    uint32_t const* v = (uint32_t const*)w;
                    if (n >= 12 and v[1] == 0x01000040) { printf("candidate %llx tag %u:", a, tag); for (int i = 0; i < 24; i++) printf(" %08x", v[i]); printf("\n"); }
                    return false;
                });
                printf("stream not found\n");
                return 1;
            }
            uint64_t va = 0;
            regions([&](uint64_t a, unsigned, uint64_t const* w, size_t n) {
                for (size_t i = 0; i + 5 < n; i++)
                    if (w[i] == (uint64_t)seg and w[i + 1] == 0x8000 and w[i + 2] == 0x8000 and (w[i + 4] >> 40) == 1 and w[i + 5] == 0x8000) { va = w[i + 4]; return true; }
                return false;
            });
            if (!va) { printf("segment %p: GPU address not found\n", seg); return 1; }
            printf("segment CPU %p GPU %llx:", seg, va);
            for (int i = 0; i < 24; i++) printf(" %08x", seg[i]);
            printf("\n");
            p->stream = va;
            p->linkIndex = 11;
            p->restore = restore = seg[11];
            if (bar) seg[10] = bar;
            seg[12] = (uint32_t)va;  // the jump's second word first, then its first word
            std::atomic_thread_fence(std::memory_order_seq_cst);
            seg[11] = 0x20000000u | (uint32_t)(va >> 32);
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
        uint64_t t0 = nowNs();
        [cb commit];
        // watch m[1] from the CPU while the GPU runs
        uint32_t firstSeen = 0, changes = 0, last = 0;
        double firstUs = -1;
        bool stopped = false;
        uint64_t stopAt = 0;
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError) {
            uint32_t c = m[1].load(std::memory_order_acquire);
            if (c != last) {
                if (firstUs < 0) { firstUs = (nowNs() - t0) / 1e3; firstSeen = c; }
                changes++;
                last = c;
            }
            uint64_t el = nowNs() - t0;
            if (loop and !stopped and el > (uint64_t)stopMs * 1000000ull) {
                if (rtt) {
                    // round trips: write k to m[0], spin until the kernel's echo m[2] is k
                    std::vector<double> rt;
                    int lost = 0;
                    for (uint32_t k = 1; k <= (uint32_t)rtt; k++) {
                        uint64_t a = nowNs();
                        m[0].store(k, std::memory_order_release);
                        while (m[2].load(std::memory_order_acquire) != k)
                            if (nowNs() - a > 10000000ull) { lost++; break; }
                        rt.push_back((nowNs() - a) / 1e3);
                        if (lost > 3) break;
                        uint64_t g = nowNs();
                        while (nowNs() - g < 20000) {}
                    }
                    std::sort(rt.begin(), rt.end());
                    printf("round trips %zu lost %d: min %.2f p10 %.2f median %.2f p90 %.2f p99 %.2f max %.1f us\n", rt.size(), lost, rt[0], rt[rt.size() / 10],
                           rt[rt.size() / 2], rt[rt.size() * 9 / 10], rt[rt.size() * 99 / 100], rt.back());
                }
                m[0].store(0xffffffffu, std::memory_order_release);
                if (cpuStop) { seg[11] = 0x40000000u; std::atomic_thread_fence(std::memory_order_seq_cst); }  // terminate
                stopped = true;
                stopAt = nowNs();
            }
            if (el > 3000000000ull) {
                printf("not completed after 3 s: m[1] %u, CPU saw it change %u times (first %u at %.0f us), m[2] %u, m[3] %u, m[4] %u; stream word %08x; exiting\n",
                       last, changes, firstSeen, firstUs, m[2].load(), m[3].load(), m[4].load(), seg ? seg[11] : 0);
                _exit(2);
            }
            usleep(50);
        }
        uint64_t tEnd = nowNs();
        if (cb.status == MTLCommandBufferStatusError) printf("error: %s\n", cb.error.description.UTF8String);
        uint32_t n = m[1].load();
        double gpu = (cb.GPUEndTime - cb.GPUStartTime) * 1e6;
        printf("%s: launches %u, GPU %.0f us = %.3f us/launch; CPU saw m[1] change %u times (first %u at %.0f us)",
               loop ? "loop" : "seq", n, gpu, gpu / n, changes, firstSeen, firstUs);
        if (loop) printf("; stopped at launch %u, m[2] %u, second dispatch %s; stop->done %.0f us", m[3].load(), m[2].load(), m[4].load() ? "ran" : "did not run",
                         stopped ? (tEnd - stopAt) / 1e3 : -1.0);
        printf("\n");
    }
}
