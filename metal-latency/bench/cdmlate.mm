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
struct Launch { device uint const* in; device atomic_uint* out; uint id; uint n; uint hash; };
static uint mix(uint h, uint x) { return (h ^ x) * 16777619u; }  // FNV-1a over words
// An order-independent hash: the sum over the words of a hash of (index, word), so that threads can
// each take a part.
static uint term(uint k, uint x) { uint h = (x ^ (k * 0x9e3779b9u)) * 0x85ebca6bu; h ^= h >> 13; return h * 0xc2b2ae35u; }
// devlaunch: the launch's pointers read from device memory with atomic loads, not as constant data
static Launch readLaunch(constant Launch& c, device atomic_uint* d, bool dev) {
  if (!dev) return c;
  ulong const in = ulong(atomic_load_explicit(&d[0], memory_order_relaxed)) | (ulong(atomic_load_explicit(&d[1], memory_order_relaxed)) << 32);
  ulong const out = ulong(atomic_load_explicit(&d[2], memory_order_relaxed)) | (ulong(atomic_load_explicit(&d[3], memory_order_relaxed)) << 32);
  return Launch{reinterpret_cast<device uint const*>(in), reinterpret_cast<device atomic_uint*>(out),
                atomic_load_explicit(&d[4], memory_order_relaxed), atomic_load_explicit(&d[5], memory_order_relaxed),
                atomic_load_explicit(&d[6], memory_order_relaxed)};
}
kernel void check(device atomic_uint* m [[buffer(0)]], device uint* args [[buffer(1)]], constant Launch& launchC [[buffer(4)]],
                  device atomic_uint* launchD [[buffer(5)]], uint i [[thread_position_in_grid]]) {
  // 31 threads: thread 0 decides; with validate, all 31 hash the inputs
  uint go = atomic_load_explicit(&m[0], memory_order_relaxed);
  atomic_thread_fence(mem_flags::mem_device, memory_order_seq_cst, thread_scope_device);  // go, then the launch
  Launch const launch = readLaunch(launchC, launchD, atomic_load_explicit(&m[10], memory_order_relaxed) != 0);
  bool const fresh = go != atomic_load_explicit(&m[2], memory_order_relaxed);
  bool const validate = atomic_load_explicit(&m[15], memory_order_relaxed) != 0;
  uint h = 0;
  if (fresh && validate) {
    // validate: take the go only once this launch's inputs are all here: its number, and the hash of
    // the input and (when the CPU resets them) the slots; otherwise idle, and look again next pass
    uint const R = atomic_load_explicit(&m[6], memory_order_relaxed);
    for (uint k = i; k < launch.n; k += 31) h += term(k, launch.in[k]);
    if (!atomic_load_explicit(&m[9], memory_order_relaxed))
      for (uint r = i; r < R; r += 31) h += term(launch.n + r, atomic_load_explicit(&launch.out[r], memory_order_relaxed));
    h = simd_sum(h);
  }
  if (i != 0) return;
  if (fresh) {
    if (validate) {
      bool const idOk = launch.id == go;
      if (!idOk || h != launch.hash) {
        atomic_fetch_add_explicit(&m[idOk ? 17 : 16], 1, memory_order_relaxed);
        args[0] = 0; args[1] = 1; args[2] = 1;
        return;
      }
    }
    atomic_store_explicit(&m[11], uint(reinterpret_cast<ulong>(launch.out)), memory_order_relaxed);  // what check used
    atomic_store_explicit(&m[12], go, memory_order_relaxed);
    if (atomic_load_explicit(&m[9], memory_order_relaxed))  // gpureset: the GPU resets the slots
      for (uint r = 0; r < atomic_load_explicit(&m[6], memory_order_relaxed); r++) atomic_store_explicit(&launch.out[r], 0, memory_order_relaxed);
    args[0] = atomic_load_explicit(&m[1], memory_order_relaxed);
    atomic_store_explicit(&m[2], go, memory_order_relaxed);
  } else {
    args[0] = 0;
  }
  args[1] = 1;
  args[2] = 1;
}
// Like the ER kernel: every thread reads its input (written by the CPU) and does atomic_fetch_max
// on R slots (reset by the CPU before each go, or by check with gpureset).
kernel void work(device atomic_uint* m [[buffer(0)]], constant Launch& launchC [[buffer(4)]], device atomic_uint* launchD [[buffer(5)]],
                 uint g [[threadgroup_position_in_grid]], uint n [[threads_per_threadgroup]], uint l [[thread_index_in_threadgroup]]) {
  uint i = g * n + l;
  Launch const launch = readLaunch(launchC, launchD, atomic_load_explicit(&m[10], memory_order_relaxed) != 0);
  device uint const* in = launch.in;
  device atomic_uint* out = launch.out;
  uint R = atomic_load_explicit(&m[6], memory_order_relaxed);
  uint x = in[i] * 2654435761u;
  x ^= x >> 13;
  uint steps = atomic_load_explicit(&m[7], memory_order_relaxed) * ((i * 37u) % 17u);  // uneven work
  uint y = x;
  for (uint k = 0; k < steps; k++) y = y * 1664525u + 1013904223u;
  if (y == 0x12345678u && steps == 0xffffffffu) x = 0;
  if (l == 0) atomic_fetch_add_explicit(&m[5], 1, memory_order_relaxed);  // threadgroups run
  if (i == 0) atomic_store_explicit(&m[13], uint(reinterpret_cast<ulong>(out)), memory_order_relaxed);  // what work used
  uint const A = atomic_load_explicit(&m[8], memory_order_relaxed);
  for (uint j = 0; j < A; j++) {
    uint z = (x + j) * 2246822519u;
    z ^= z >> 15;
    atomic_fetch_max_explicit(&out[(i + j) % R], z, memory_order_relaxed);
  }
}
kernel void done(device atomic_uint* m [[buffer(0)]], constant Launch& launchC [[buffer(4)]], device atomic_uint* launchD [[buffer(5)]],
                 uint i [[thread_position_in_grid]], uint n [[threads_per_grid]]) {
  if (i != 0 || n != 30) return;
  if (atomic_load_explicit(&m[15], memory_order_relaxed)) {
    // validate: the hash of the results as the GPU sees them, in done's cache line
    Launch const launch = readLaunch(launchC, launchD, true);
    uint h = 2166136261u;
    for (uint r = 0; r < atomic_load_explicit(&m[6], memory_order_relaxed); r++) h = mix(h, atomic_load_explicit(&launch.out[r], memory_order_relaxed));
    atomic_store_explicit(&m[14], h, memory_order_relaxed);
  }
  if (atomic_load_explicit(&m[18], memory_order_relaxed))  // cond: no check, done is the launch's number
    atomic_store_explicit(&m[3], readLaunch(launchC, launchD, false).id, memory_order_relaxed);
  else
    atomic_store_explicit(&m[3], atomic_load_explicit(&m[2], memory_order_relaxed), memory_order_relaxed);
})";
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
// Reproduces results seen late in the GPU loop (metal-latency/NOTES.md): the patched loop check |
// work | done of cdmind.mm, the work like the ER kernel (input written by the CPU, atomic_fetch_max on
// R slots reset by the CPU before each go), and many round trips with no pause; after each, the CPU
// compares the slots with the expected maxima, and again a little later.
// usage: cdmlate G T R [rtt<N>] [bar<hex>] [barwork<hex>]
//   G threadgroups of T threads, R slots; bar: the barrier after every dispatch (default 60000170);
//   barwork: the barrier after the work only; iters<N>: work before the atomic, uneven (0 to 16 N steps);
//   validate: check takes a go only once the launch's number and the hash of its inputs match, done
//   writes the hash of the results next to done, and the CPU re-reads the results until it matches;
//   cpufence<K>: the CPU's barrier before go and after done (0 dmb ish, 1 dmb osh, 2 dmb sy, 3 dsb sy);
//   devlaunch: the kernels read the launch's pointers from device memory with atomic loads, not as
//   constant data; gpureset: check resets the slots, the CPU never writes them; atoms<N>: atomic_fetch_max per thread (default 1); vary: 1 to G threadgroups, a different number for each round trip; gap<us>: a pause of 0 to <us> us between round trips, varying
static uint32_t mix(uint32_t h, uint32_t x) { return (h ^ x) * 16777619u; }
static uint32_t term(uint32_t k, uint32_t x) { uint32_t h = (x ^ (k * 0x9e3779b9u)) * 0x85ebca6bu; h ^= h >> 13; return h * 0xc2b2ae35u; }
// The CPU's barrier before go and after done: 0 the C++ fence (dmb ish), 1 dmb osh, 2 dmb sy, 3 dsb sy
static void cpuBarrier(int kind)
{
    switch (kind) {
    case 0: std::atomic_thread_fence(std::memory_order_seq_cst); break;
    case 1: __builtin_arm_dmb(0x3); break;
    case 2: __builtin_arm_dmb(0xF); break;
    case 3: __builtin_arm_dsb(0xF); break;
    }
}
int main(int argc, char** argv)
{
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        if (argc < 4) { printf("usage: cdmlate G T R [rtt<N>] [bar<hex>] [barwork<hex>]\n"); return 1; }
        uint32_t G = (uint32_t)atol(argv[1]), T = (uint32_t)atol(argv[2]), R = (uint32_t)atol(argv[3]);
        long rtt = 1000000;
        uint32_t bar = 0x60000170, barWork = 0, iters = 0, gapUs = 0, idleMs = 0;
        bool vary = false, writeCombined = false, own = false, cond = false, barAfterCond = true, call = false;
        uint32_t atoms = 1, gpuReset = 0, devLaunch = 0;
        int cpuFence = 0;
        uint32_t validate = 0;
        for (int a = 4; a < argc; a++) {
            if (!strncmp(argv[a], "rtt", 3)) rtt = atol(argv[a] + 3);
            else if (!strncmp(argv[a], "iters", 5)) iters = (uint32_t)atol(argv[a] + 5);
            else if (!strcmp(argv[a], "vary")) vary = true;
            else if (!strcmp(argv[a], "gpureset")) gpuReset = 1;
            else if (!strcmp(argv[a], "devlaunch")) devLaunch = 1;
            else if (!strcmp(argv[a], "validate")) validate = 1;
            else if (!strcmp(argv[a], "wc")) writeCombined = true;
            else if (!strcmp(argv[a], "own")) own = true;
            else if (!strcmp(argv[a], "cond")) cond = own = true;
            else if (!strcmp(argv[a], "nobarcond")) barAfterCond = false;
            else if (!strcmp(argv[a], "call")) call = cond = own = true;
            else if (!strncmp(argv[a], "cpufence", 8)) cpuFence = atoi(argv[a] + 8);
            else if (!strncmp(argv[a], "atoms", 5)) atoms = (uint32_t)atol(argv[a] + 5);
            else if (!strncmp(argv[a], "gap", 3)) gapUs = (uint32_t)atol(argv[a] + 3);
            else if (!strncmp(argv[a], "idle", 4)) idleMs = (uint32_t)atol(argv[a] + 4);
            else if (!strncmp(argv[a], "barwork", 7)) barWork = (uint32_t)strtoul(argv[a] + 7, nullptr, 16);
            else if (!strncmp(argv[a], "bar", 3)) bar = (uint32_t)strtoul(argv[a] + 3, nullptr, 16);
        }
        if (barWork == 0) barWork = bar;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        id<MTLComputePipelineState> psCheck = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"check"] error:&e];
        id<MTLComputePipelineState> psWork = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"work"] error:&e];
        id<MTLComputePipelineState> psDone = [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"done"] error:&e];
        MTLResourceOptions shared = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked |
                                    (writeCombined ? MTLResourceCPUCacheModeWriteCombined : 0);
        id<MTLBuffer> mb = [d newBufferWithLength:128 options:shared];
        id<MTLBuffer> args = [d newBufferWithLength:64 options:shared];
        // Two of each, alternating between round trips, reached only through the launch buffer (like
        // two constraints' buffers in CumulativeMetal).
        id<MTLBuffer> outs[2], ins[2];
        for (int c = 0; c < 2; c++) {
            outs[c] = [d newBufferWithLength:std::max<size_t>(64, R * 4) options:shared];
            ins[c] = [d newBufferWithLength:std::max<size_t>(64, (size_t)G * T * 4) options:shared];
        }
        id<MTLBuffer> launch = [d newBufferWithLength:64 options:shared];
        uint64_t* launchw = (uint64_t*)launch.contents;
        id<MTLResidencySet> rs = [d newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&e];
        // own: the loop's commands in a buffer of ours (Mesa's cmdbuf.xml format), Metal's stream only
        // linking to it
        id<MTLBuffer> ownBuf = [d newBufferWithLength:4096 options:shared];
        uint32_t* ownw = (uint32_t*)ownBuf.contents;
        // cond: the CPU's go, alone in its buffer (the GPU never writes it)
        id<MTLBuffer> goBuf = [d newBufferWithLength:64 options:shared];
        auto* goWord = (std::atomic<uint32_t>*)goBuf.contents;
        goWord->store(0);
        for (id<MTLBuffer> x : {outs[0], outs[1], ins[0], ins[1], launch, ownBuf, goBuf}) [rs addAllocation:x];
        [rs commit];
        [q addResidencySet:rs];
        auto* m = (std::atomic<uint32_t>*)mb.contents;
        for (int i = 0; i < 32; i++) m[i] = 0;
        m[6] = R;
        m[7] = iters;
        m[8] = atoms;
        m[9] = gpuReset;
        m[10] = devLaunch;
        m[15] = validate;
        m[18] = cond;
        uint32_t* argsw = (uint32_t*)args.contents;
        argsw[0] = 0; argsw[1] = 1; argsw[2] = 1;

        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en setComputePipelineState:psCheck];
        [en setBuffer:mb offset:0 atIndex:0];
        [en setBuffer:args offset:0 atIndex:1];
        [en setBuffer:launch offset:0 atIndex:4];
        [en setBuffer:launch offset:0 atIndex:5];
        [en dispatchThreads:MTLSizeMake(31, 1, 1) threadsPerThreadgroup:MTLSizeMake(31, 1, 1)];
        [en setComputePipelineState:psWork];
        [en setBuffer:launch offset:0 atIndex:4];
        [en setBuffer:launch offset:0 atIndex:5];
        [en dispatchThreadgroupsWithIndirectBuffer:args indirectBufferOffset:0 threadsPerThreadgroup:MTLSizeMake(T, 1, 1)];
        [en setComputePipelineState:psDone];
        [en setBuffer:launch offset:0 atIndex:4];
        [en setBuffer:launch offset:0 atIndex:5];
        [en dispatchThreads:MTLSizeMake(30, 1, 1) threadsPerThreadgroup:MTLSizeMake(30, 1, 1)];
        [en dispatchThreads:MTLSizeMake(29, 1, 1) threadsPerThreadgroup:MTLSizeMake(29, 1, 1)];
        [en endEncoding];
        uint32_t* seg = nullptr;
        regions([&](uint64_t a, unsigned tag, uint64_t const* w, size_t n) {
            uint32_t const* v = (uint32_t const*)w;
            if (tag == 100 and n >= 8 and v[3] == 0x40000001 and v[4] == 31 and v[7] == 31 and v[10] == 0x60000160) { seg = (uint32_t*)a; return true; }
            return false;
        });
        if (!seg) { printf("stream not found\n"); return 1; }
        std::vector<int> b;
        for (int i = 0; i < 128 and b.size() < 4; i++) if (seg[i] == 0x60000160) b.push_back(i);
        if (b.size() != 4 or seg[b[1] + 5] != 30 or seg[b[2] + 5] != 29) { printf("unexpected layout\n"); return 1; }
        uint32_t* stopWord = nullptr;
        if (cond) {
            // No check kernel: two sections, each a conditional link to itself while go is its parity
            // (the CDM spins there), then [barrier] work | barrier | done | barrier; the second ends
            // with a link back to the first. Conditional link (bit 27; bits 25-26: 01 taken if the word
            // at the address equals word 4, 10 if not): 20000000 | 0a000000 | target hi, target lo,
            // address lo, address hi, value.
            uint64_t const base = ownBuf.gpuAddress, goAddress = goBuf.gpuAddress;
            int n = 0;
            int sections[2];
            if (call) {
                // call: the body once, as a subroutine (Stream Link with return, bit 28; Stream
                // Return 80000000 at its end); each section: the conditional link to itself, then
                // a call of the body
                int const body = 32;
                for (int par = 0; par < 2; par++) {
                    uint64_t const self = base + n * 4, target = base + body * 4;
                    ownw[n++] = 0x20000000u | 0x0a000000u | uint32_t(self >> 32);
                    ownw[n++] = uint32_t(self);
                    ownw[n++] = uint32_t(goAddress);
                    ownw[n++] = uint32_t(goAddress >> 32);
                    ownw[n++] = uint32_t(par);
                    ownw[n++] = 0x20000000u | 0x10000000u | uint32_t(target >> 32);
                    ownw[n++] = uint32_t(target);
                }
                ownw[n] = 0x20000000u | uint32_t(base >> 32);
                ownw[n + 1] = uint32_t(base);
                stopWord = ownw + n;
                int k = body;
                if (barAfterCond) ownw[k++] = bar;
                for (int i = b[0] + 1; i < b[1]; i++) ownw[k++] = seg[i];
                ownw[k++] = barWork;
                for (int i = b[1] + 1; i < b[2]; i++) ownw[k++] = seg[i];
                ownw[k++] = bar;
                ownw[k++] = 0x80000000u;
                ownw[k++] = 0;
            }
            for (int par = 0; par < 2 and !call; par++) {
                sections[par] = n;
                uint64_t const self = base + n * 4;
                ownw[n++] = 0x20000000u | 0x0a000000u | uint32_t(self >> 32);
                ownw[n++] = uint32_t(self);
                ownw[n++] = uint32_t(goAddress);
                ownw[n++] = uint32_t(goAddress >> 32);
                ownw[n++] = uint32_t(par);
                if (barAfterCond) ownw[n++] = bar;
                for (int i = b[0] + 1; i < b[1]; i++) ownw[n++] = seg[i];
                ownw[n++] = barWork;
                for (int i = b[1] + 1; i < b[2]; i++) ownw[n++] = seg[i];
                ownw[n++] = bar;
            }
            if (!call) {
                ownw[n] = 0x20000000u | uint32_t(base >> 32);
                ownw[n + 1] = uint32_t(base);
                stopWord = ownw + n;
            }
            seg[1] = uint32_t(base);
            seg[0] = 0x20000000u | uint32_t(base >> 32);
            std::atomic_thread_fence(std::memory_order_seq_cst);
        } else if (own) {
            // check | barrier | work | barrier | done | barrier copied, our barriers, a link back to the start
            int const n = b[2] + 1;
            for (int i = 0; i < n; i++) ownw[i] = seg[i];
            ownw[b[0]] = bar; ownw[b[1]] = barWork; ownw[b[2]] = bar;
            uint64_t const va = ownBuf.gpuAddress;
            ownw[n] = 0x20000000u | (uint32_t)(va >> 32);
            ownw[n + 1] = (uint32_t)va;
            seg[1] = (uint32_t)va;  // Metal's first dispatch becomes a link to ours
            seg[0] = 0x20000000u | (uint32_t)(va >> 32);
            stopWord = ownw + n;
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
        uint64_t va = 0;
        if (!own) regions([&](uint64_t, unsigned, uint64_t const* w, size_t n) {
            for (size_t i = 0; i + 5 < n; i++)
                if (w[i] == (uint64_t)seg and w[i + 1] == 0x8000 and w[i + 2] == 0x8000 and (w[i + 4] >> 40) == 1 and w[i + 5] == 0x8000) { va = w[i + 4]; return true; }
            return false;
        });
        if (!own) {
            if (!va) { printf("GPU address of the stream not found\n"); return 1; }
            int link = b[2] + 1;
            seg[b[0]] = bar; seg[b[1]] = barWork; seg[b[2]] = bar;
            seg[link + 1] = (uint32_t)va;
            std::atomic_thread_fence(std::memory_order_seq_cst);
            seg[link] = 0x20000000u | (uint32_t)(va >> 32);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            stopWord = seg + link;
        }
        [cb commit];
        uint64_t t0 = nowNs();
        while (m[2].load() != 0 or nowNs() - t0 < 50000000ull) {}
        if (idleMs) { printf("loop running, idle for %u ms\n", idleMs); fflush(stdout); usleep(idleMs * 1000); }  // idle<ms>: the loop waits, no launch
        std::vector<uint32_t> want(R);
        long wrong = 0, lost = 0, laterRight = 0, rereads = 0, hashTimeouts = 0;
        uint64_t rereadNs = 0;
        std::vector<uint32_t> prevWant[2] = {std::vector<uint32_t>(R), std::vector<uint32_t>(R)};
        uint32_t tgPrev = m[5].load();
        uint64_t start = nowNs();
        for (long k = 1; k <= rtt; k++) {
            int const c = k & 1;
            uint32_t* outw = (uint32_t*)outs[c].contents;
            uint32_t* inw = (uint32_t*)ins[c].contents;
            launchw[0] = ins[c].gpuAddress;
            launchw[1] = outs[c].gpuAddress;
            uint32_t const Gk = vary ? 1 + uint32_t(k * 2654435761u >> 7) % G : G, N = Gk * T;
            for (uint32_t i = 0; i < N; i++) inw[i] = uint32_t(k) * 7919u + i;
            if (!gpuReset) for (uint32_t r = 0; r < R; r++) outw[r] = 0;
            {
                uint32_t* lw32 = (uint32_t*)launchw;
                uint32_t h = 0;
                for (uint32_t i = 0; i < N; i++) h += term(i, inw[i]);
                if (!gpuReset) for (uint32_t r = 0; r < R; r++) h += term(N + r, 0);
                lw32[4] = uint32_t(k);
                lw32[5] = N;
                lw32[6] = h;
            }
            cpuBarrier(cpuFence);
            if (cond) {
                argsw[0] = Gk;  // the CDM reads them when it launches the work
                goWord->store(uint32_t(k & 1), std::memory_order_release);
            } else {
                m[1].store(Gk, std::memory_order_relaxed);
                m[0].store(uint32_t(k), std::memory_order_release);
            }
            std::fill(want.begin(), want.end(), 0);
            for (uint32_t i = 0; i < N; i++) {
                uint32_t x = inw[i] * 2654435761u;
                x ^= x >> 13;
                for (uint32_t j = 0; j < atoms; j++) {
                    uint32_t z = (x + j) * 2246822519u;
                    z ^= z >> 15;
                    want[(i + j) % R] = std::max(want[(i + j) % R], z);
                }
            }
            uint64_t a = nowNs();
            while (m[3].load(std::memory_order_acquire) != uint32_t(k))
                if (nowNs() - a > 100000000ull) { lost++; break; }
            if (lost > 0) break;
            cpuBarrier(cpuFence);
            if (validate) {
                uint32_t const want = m[14].load(std::memory_order_acquire);
                uint64_t const v0 = nowNs();
                for (int tries = 0;; tries++) {
                    uint32_t h = 2166136261u;
                    for (uint32_t r = 0; r < R; r++) h = mix(h, ((volatile uint32_t*)outw)[r]);
                    if (h == want) { if (tries) { rereads++; rereadNs = std::max(rereadNs, nowNs() - v0); } break; }
                    if (nowNs() - v0 > 10000000ull) { hashTimeouts++; break; }
                }
            }
            if (gapUs) { uint64_t g = nowNs(), p = (uint64_t(k) * 2654435761u % (gapUs + 1)) * 1000; while (nowNs() - g < p) {} }
            uint32_t const tgNow = m[5].load(std::memory_order_acquire);
            std::vector<uint32_t> atDone(outw, outw + R);
            int bad = 0;
            for (uint32_t r = 0; r < R; r++) bad += outw[r] != want[r];
            if (!bad) { tgPrev = tgNow; prevWant[c] = want; }
            if (bad) {
                wrong++;
                uint64_t g = nowNs();
                while (nowNs() - g < 100000) {}
                int still = 0;
                for (uint32_t r = 0; r < R; r++) still += outw[r] != want[r];
                laterRight += still == 0;
                uint32_t const tgLater = m[5].load();
                if (wrong <= 5)
                    printf("    out buffers %08x %08x; this go's %08x; check used %08x (go %u), work used %08x\n", uint32_t(outs[0].gpuAddress), uint32_t(outs[1].gpuAddress),
                           uint32_t(outs[c].gpuAddress), m[11].load(), m[12].load(), m[13].load());
                if (wrong <= 2) {
                    // The wrong slots: at done, 100 us later, expected; and the previous launch's maxima in this buffer
                    for (uint32_t r = 0; r < R; r++)
                        if (atDone[r] != want[r] or outw[r] != want[r])
                            printf("    slot %u: at done %08x, later %08x, expected %08x, this buffer's previous %08x\n", r, atDone[r], outw[r], want[r], prevWant[c][r]);
                }
                if (wrong <= 5) printf("  go %ld (%u threadgroups): %d of %u slots wrong at done, %d 100 us later; threadgroups run since the last go: %u at done, %u later\n",
                                       k, Gk, bad, R, still, tgNow - tgPrev, tgLater - tgPrev);
                tgPrev = tgLater;
                prevWant[c] = want;
                continue;
            }
        }
        double secs = (nowNs() - start) / 1e9;
        *stopWord = 0x40000000u;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (cond) {
            // to the terminate: empty launches until the second section has run
            for (int j = 0; j < 2 and cb.status != MTLCommandBufferStatusCompleted; j++) {
                argsw[0] = 0;
                ((uint32_t*)launchw)[4] = uint32_t(rtt + 1 + j);
                goWord->store(uint32_t((rtt + 1 + j) & 1), std::memory_order_release);
                uint64_t g = nowNs();
                while (nowNs() - g < 5000000ull and cb.status != MTLCommandBufferStatusCompleted) {}
            }
        }
        t0 = nowNs();
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError)
            if (nowNs() - t0 > 3000000000ull) { printf("did not stop\n"); _exit(2); }
        if (validate) printf("validate: go not taken %u times (stale launch number), %u times (inputs' hash); results re-read %ld times (longest %.1f us), hash never matched %ld\n",
                             m[16].load(), m[17].load(), rereads, rereadNs / 1e3, hashTimeouts);
        printf("own %d cond %d call %d barcond %d atoms %u iters %u gap %u vary %d gpureset %u devlaunch %u cpufence %d: ", own, cond, call, barAfterCond, atoms, iters, gapUs, vary, gpuReset, devLaunch, cpuFence);
        printf("G %u T %u R %u bar %08x barwork %08x: %ld round trips in %.1f s (%.2f us each), lost %ld, wrong at done %ld (right 100 us later %ld)\n",
               G, T, R, bar, barWork, rtt, secs, secs * 1e6 / rtt, lost, wrong, laterRight);
    }
}
