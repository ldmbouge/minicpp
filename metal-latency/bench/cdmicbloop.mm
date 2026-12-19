#import <Metal/Metal.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>
// The GPU loop hosted by an indirect command buffer, each constraint's launch built once at post.
// An ICB of K + 2 compute commands (public API): command 0 becomes a jump to a loop buffer of ours;
// command k (1..K) is constraint k (kernel workA or workB, its own data buffer bound at index 0),
// made indirect in place (threadgroups read from the first words of its buffer) and callable alone
// (Stream Returns after it); command K + 1 is done (writes the round trip's number). The loop, two
// sections alternating on the parity of go: conditional link to itself while go is its parity;
// barrier 600fffff; if stop, jump to a final Return (executeCommandsInBuffer returns, the command
// buffer completes); select on sel (chain of "sel != k: jump over", or a tree on "sel < m") and call
// command sel; barrier; call done; barrier. Per round trip the CPU writes the constraint's inputs,
// thread count and threadgroups, sel, then flips go, waits for done and checks every output.
// gosel: go = 2 sel + parity, the spin selecting the command itself (sel 0: stop), no link after the barrier.
// pubgrid: no indirect conversion; each round trip the CPU sets the grid with public API
// (concurrentDispatchThreadgroups on the selected command), our words being only control flow.
// usage: cdmicbloop [K<n>] [G<max>] [T<n>] [R<n>] [atoms<n>] [rtt<n>] [fixed<k>|rr|rand] [vary]
//                   [tree] [spinstop] [gosel] [pubgrid] [reencode<every>] [rpipe] [dump]
static uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
// Data buffer of a constraint (words): 0-2 indirect threadgroups; 32 id; 33 n; 34 runs (GPU); 35 salt;
// 36 R; 37 atoms; 38 Nmax; 39 threadgroups run (GPU); 64.. slots; 128.. inputs; 128 + Nmax.. outputs
enum { ARGS = 0, ID = 32, NT = 33, RUNS = 34, SALT = 35, NR = 36, ATOMS = 37, NMAX = 38, TGS = 39, SLOTS = 64, IN = 128 };
// Control buffer (words, a cache line of 128 bytes each): go, stop, sel, id, done, done count
enum { GO = 0, STOP = 32, CSEL = 64, CID = 96, DONE = 128, DONES = 160 };
static const char* src = R"(#include <metal_stdlib>
using namespace metal;
static uint fA(uint x, uint id, uint salt) { uint y = (x ^ (id * 0x9e3779b9u)) * 0x85ebca6bu; y ^= y >> 13; return y + salt * 0x27d4eb2fu; }
static uint fB(uint x, uint id, uint salt) { uint y = (x + id * 2246822519u) * 0xc2b2ae35u; y ^= y >> 16; return y ^ (salt * 0x165667b1u); }
template <int V> static void work(device atomic_uint* b, uint g, uint T, uint l) {
  if (l == 0) atomic_fetch_add_explicit(&b[39], 1u, memory_order_relaxed);
  uint const i = g * T + l, n = atomic_load_explicit(&b[33], memory_order_relaxed);
  if (i >= n) return;
  uint const id = atomic_load_explicit(&b[32], memory_order_relaxed), salt = atomic_load_explicit(&b[35], memory_order_relaxed);
  uint const R = atomic_load_explicit(&b[36], memory_order_relaxed), A = atomic_load_explicit(&b[37], memory_order_relaxed);
  device uint* w = reinterpret_cast<device uint*>(b);
  uint const y = V == 0 ? fA(w[128 + i], id, salt) : fB(w[128 + i], id, salt);
  w[128 + w[38] + i] = y;
  for (uint j = 0; j < A; j++) { uint z = (y + j) * 2246822519u; z ^= z >> 15; atomic_fetch_max_explicit(&b[64 + (i + j) % R], z, memory_order_relaxed); }
  if (i == 0) atomic_fetch_add_explicit(&b[34], 1u, memory_order_relaxed);
}
kernel void workA(device atomic_uint* b [[buffer(0)]], uint g [[threadgroup_position_in_grid]], uint T [[threads_per_threadgroup]], uint l [[thread_index_in_threadgroup]]) { work<0>(b, g, T, l); }
kernel void workB(device atomic_uint* b [[buffer(0)]], uint g [[threadgroup_position_in_grid]], uint T [[threads_per_threadgroup]], uint l [[thread_index_in_threadgroup]]) { work<1>(b, g, T, l); }
kernel void done(device atomic_uint* c [[buffer(0)]], uint i [[thread_position_in_grid]]) {
  if (i != 0) return;
  atomic_store_explicit(&c[128], atomic_load_explicit(&c[96], memory_order_relaxed), memory_order_relaxed);
  atomic_fetch_add_explicit(&c[160], 1u, memory_order_relaxed);
}
)";
static uint32_t fA(uint32_t x, uint32_t id, uint32_t salt) { uint32_t y = (x ^ (id * 0x9e3779b9u)) * 0x85ebca6bu; y ^= y >> 13; return y + salt * 0x27d4eb2fu; }
static uint32_t fB(uint32_t x, uint32_t id, uint32_t salt) { uint32_t y = (x + id * 2246822519u) * 0xc2b2ae35u; y ^= y >> 16; return y ^ (salt * 0x165667b1u); }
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
// Latencies in 10 ns bins up to 1 ms
struct Hist {
    std::vector<uint64_t> bins = std::vector<uint64_t>(100001);
    uint64_t n = 0, max = 0;
    void add(uint64_t ns) { bins[std::min<uint64_t>(ns / 10, 100000)]++; n++; max = std::max(max, ns); }
    double q(double p) const
    {
        if (!n) return 0;
        uint64_t const want = uint64_t(p * (n - 1));
        uint64_t acc = 0;
        for (size_t i = 0; i < bins.size(); i++) if ((acc += bins[i]) > want) return (i * 10 + 5) / 1e3;
        return max / 1e3;
    }
};
int main(int argc, char** argv)
{
    @autoreleasepool {
        setvbuf(stdout, nullptr, _IONBF, 0);
        int K = 4, pattern = 1, fixedSel = 1;  // pattern: 0 fixed, 1 round-robin, 2 random
        uint32_t Gmax = 11, T = 32, R = 18, atoms = 16;
        long rtt = 1000000, reencodeEvery = 0;
        bool vary = false, tree = false, spinStop = false, rpipe = false, dump = false, pubgrid = false, gosel = false;
        for (int a = 1; a < argc; a++) {
            if (!strncmp(argv[a], "atoms", 5)) atoms = (uint32_t)atol(argv[a] + 5);
            else if (!strncmp(argv[a], "rtt", 3)) rtt = atol(argv[a] + 3);
            else if (!strncmp(argv[a], "fixed", 5)) { pattern = 0; fixedSel = atoi(argv[a] + 5); }
            else if (!strcmp(argv[a], "rr")) pattern = 1;
            else if (!strcmp(argv[a], "rand")) pattern = 2;
            else if (!strcmp(argv[a], "vary")) vary = true;
            else if (!strcmp(argv[a], "tree")) tree = true;
            else if (!strcmp(argv[a], "spinstop")) spinStop = true;
            else if (!strcmp(argv[a], "pubgrid")) pubgrid = true;
            else if (!strcmp(argv[a], "gosel")) gosel = true;
            else if (!strncmp(argv[a], "reencode", 8)) reencodeEvery = atol(argv[a] + 8);
            else if (!strcmp(argv[a], "rpipe")) rpipe = true;
            else if (!strcmp(argv[a], "dump")) dump = true;
            else if (argv[a][0] == 'K') K = atoi(argv[a] + 1);
            else if (argv[a][0] == 'G') Gmax = (uint32_t)atol(argv[a] + 1);
            else if (argv[a][0] == 'T') T = (uint32_t)atol(argv[a] + 1);
            else if (argv[a][0] == 'R') R = (uint32_t)atol(argv[a] + 1);
            else { printf("unknown option %s\n", argv[a]); return 1; }
        }
        if (K < 1 or R < 1 or R > 64 or T == 27 or T == 30 or fixedSel < 1 or fixedSel > K) { printf("bad options\n"); return 1; }
        uint32_t const Nmax = Gmax * T;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLCommandQueue> q = [d newCommandQueue];
        NSError* e = nil;
        id<MTLLibrary> lib = [d newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&e];
        if (!lib) { printf("%s\n", e.localizedDescription.UTF8String); return 1; }
        auto pipeline = [&](NSString* name) {
            MTLComputePipelineDescriptor* pd = [MTLComputePipelineDescriptor new];
            pd.computeFunction = [lib newFunctionWithName:name];
            pd.supportIndirectCommandBuffers = YES;
            return [d newComputePipelineStateWithDescriptor:pd options:0 reflection:nil error:nil];
        };
        id<MTLComputePipelineState> psWork[2] = {pipeline(@"workA"), pipeline(@"workB")}, psDone = pipeline(@"done");
        if (T > psWork[0].maxTotalThreadsPerThreadgroup) { printf("T too large\n"); return 1; }
        MTLResourceOptions const shared = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        id<MTLBuffer> ctl = [d newBufferWithLength:4096 options:shared];
        id<MTLBuffer> ownBuf = [d newBufferWithLength:65536 options:shared];
        // two data buffers per constraint: data[0][k] bound at the start, data[1][k] for reencode
        std::vector<id<MTLBuffer>> data[2];
        size_t const dataBytes = (IN + 2 * size_t(Nmax)) * 4;
        for (int k = 0; k <= K; k++)
            for (int j = 0; j < 2; j++) data[j].push_back([d newBufferWithLength:dataBytes options:shared]);
        id<MTLResidencySet> rs = [d newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&e];
        [rs addAllocation:ctl];
        [rs addAllocation:ownBuf];
        for (int k = 1; k <= K; k++) for (int j = 0; j < 2; j++) [rs addAllocation:data[j][k]];
        [rs commit];
        [q addResidencySet:rs];
        // Commands: 0 (threadgroup 27, becomes the jump), 1..K constraints (threadgroup T), K + 1 done (30)
        MTLIndirectCommandBufferDescriptor* idd = [MTLIndirectCommandBufferDescriptor new];
        idd.commandTypes = MTLIndirectCommandTypeConcurrentDispatch;
        idd.inheritBuffers = NO;
        idd.inheritPipelineState = NO;
        idd.maxKernelBufferBindCount = 1;
        int const C = K + 2;
        id<MTLIndirectCommandBuffer> icb = [d newIndirectCommandBufferWithDescriptor:idd maxCommandCount:C options:0];
        std::vector<id<MTLIndirectComputeCommand>> cmdObj;
        for (int k = 0; k < C; k++) cmdObj.push_back([icb indirectComputeCommandAtIndex:k]);
        std::vector<int> variant(K + 1), bound(K + 1, 0);  // per command: its kernel, and which of its two buffers
        auto encode = [&](int k) {
            id<MTLIndirectComputeCommand> c = cmdObj[k];
            if (k == 0 or k == K + 1) {
                [c setComputePipelineState:psDone];
                [c setKernelBuffer:ctl offset:0 atIndex:0];
                [c concurrentDispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(k ? 30 : 27, 1, 1)];
            } else {
                [c setComputePipelineState:psWork[variant[k]]];
                [c setKernelBuffer:data[bound[k]][k] offset:0 atIndex:0];
                [c concurrentDispatchThreadgroups:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(T, 1, 1)];
            }
        };
        for (int k = 1; k <= K; k++) variant[k] = (k - 1) & 1;
        for (int k = 0; k < C; k++) encode(k);
        id<MTLCommandBuffer> cb = [q commandBuffer];
        id<MTLComputeCommandEncoder> en = [cb computeCommandEncoder];
        [en useResource:icb usage:MTLResourceUsageRead];
        [en executeCommandsInBuffer:icb withRange:NSMakeRange(0, C)];
        [en endEncoding];
        // The ICB's commands (after ffffffff ffffffff, 12 words each: barrier slot, 10-word launch with
        // the threadgroup size at its word 7, barrier slot), and their GPU address from Metal's call
        uint32_t* cmd = nullptr;
        regions([&](uint32_t* w, size_t n) {
            for (size_t i = 0; i + 12 * C + 2 < n; i++)
                if (w[i] == 0xffffffff and w[i + 1] == 0xffffffff and w[i + 2] == 0x60000000 and w[i + 2 + 8] == 27 and w[i + 2 + 12 + 8] == T and
                    w[i + 2 + 12 * (K + 1) + 8] == 30) { cmd = w + i + 2; return true; }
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
        auto addr = [&](int k) { return target + 48 * uint64_t(k) + 4; };  // command k's launch
        // Launch of command k as Metal writes it: 00000000 00000004 400006xx 40000000, grid (g T, 1, 1)
        // in threads, threadgroup (T, 1, 1); a re-encode leaves word 0 as it was (our indirect bit)
        auto direct = [&](int k, uint32_t t, uint32_t g) {
            uint32_t const* l = cmd + 12 * k + 1;
            return (l[0] & ~0x08000000u) == 0 and l[1] == 4 and (l[2] & 0xfffff000u) == 0x40000000u and l[3] == 0x40000000u and l[4] == g * t and l[5] == 1 and l[6] == 1 and
                   l[7] == t and l[8] == 1 and l[9] == 1;
        };
        // Returns after command k: indirect, its last launch word (unused), its trailing slot, and the
        // next command's leading slot (we call at the launch, never at that slot); pubgrid, the two slots
        auto returns = [&](int k) {
            if (!pubgrid and k <= K) cmd[12 * k + 10] = 0x80000000u;
            cmd[12 * k + 11] = cmd[12 * k + 12] = 0x80000000u;
        };
        // post: the launch made indirect in place (9 words, threadgroups from the data buffer's words
        // 0-2: {l0 | 08000000, l1, l2, l3, args hi, args lo, l7, l8, l9}), then the Returns
        auto post = [&](int k) {
            if (!pubgrid) {
                uint32_t* l = cmd + 12 * k + 1;
                uint64_t const a = data[bound[k]][k].gpuAddress + 4 * ARGS;
                uint32_t const ind[9] = {l[0] | 0x08000000u, l[1], l[2], l[3], uint32_t(a >> 32), uint32_t(a), l[7], l[8], l[9]};
                memcpy(l, ind, sizeof(ind));
            }
            returns(k);
        };
        for (int k = 1; k <= K; k++) if (!direct(k, T, 1)) { printf("command %d not as expected\n", k); return 1; }
        if (!direct(K + 1, 30, 1)) { printf("done command not as expected\n"); return 1; }
        // Buffers: set up only after the scans (so they cannot match)
        uint32_t* cw = (uint32_t*)ctl.contents;
        memset(cw, 0, 4096);
        auto* go = (std::atomic<uint32_t>*)(cw + GO);
        auto* doneW = (std::atomic<uint32_t>*)(cw + DONE);
        for (int k = 1; k <= K; k++)
            for (int j = 0; j < 2; j++) {
                uint32_t* w = (uint32_t*)data[j][k].contents;
                memset(w, 0, dataBytes);
                w[ARGS] = 1; w[ARGS + 1] = 1; w[ARGS + 2] = 1;
                w[SALT] = uint32_t(100 * k + j);
                w[NR] = R;
                w[ATOMS] = atoms;
                w[NMAX] = Nmax;
            }
        for (int k = 1; k <= K; k++) post(k);
        returns(K + 1);  // done: callable alone
        // The loop, in ownBuf
        uint32_t* w = (uint32_t*)ownBuf.contents;
        uint64_t const base = ownBuf.gpuAddress, ctlA = ctl.gpuAddress;
        int n = 0;
        std::vector<int> lab;
        std::vector<std::pair<int, int>> fix;
        auto label = [&] { lab.push_back(-1); return int(lab.size()) - 1; };
        auto bind = [&](int l) { lab[l] = n; };
        auto linkL = [&](uint32_t flags, int l) { fix.push_back({n, l}); w[n++] = 0x20000000u | flags; w[n++] = 0; };
        auto call = [&](uint64_t to) { w[n++] = 0x30000000u | uint32_t(to >> 32); w[n++] = uint32_t(to); };
        // conditional link: taken if ctl word OP value (1 less, 2 equal, 5 not equal)
        auto cond = [&](uint32_t op, int l, int word, uint32_t value) {
            linkL(0x08000000u | op << 24, l);
            uint64_t const a = ctlA + 4 * word;
            w[n++] = uint32_t(a); w[n++] = uint32_t(a >> 32); w[n++] = value;
        };
        enum { LESS = 1, EQUAL = 2, NOTEQUAL = 5 };
        int const final = label(), start = label();
        auto select = [&](auto& self, int lo, int hi, int end) -> void {
            if (lo == hi) {
                cond(NOTEQUAL, end, CSEL, uint32_t(lo));
                call(addr(lo));
                linkL(0, end);
            } else {
                int const left = label(), mid = (lo + hi) / 2;
                cond(LESS, left, CSEL, uint32_t(mid + 1));
                self(self, mid + 1, hi, end);
                bind(left);
                self(self, lo, mid, end);
            }
        };
        // gosel: go = 2 sel + parity, the spin dispatching by itself (sel 0: stop); section p waits for
        // the other parity: "go == 2 j + q: to body j" for j = 0..K (chain, or a tree on go < 2 m),
        // then back to its start; body j: barrier, call j, barrier, call done, barrier, to the other section
        int const other = gosel ? label() : -1;
        for (int par = 0; par < 2 and gosel; par++) {
            int const sec = par ? other : start, next = par ? start : other;
            uint32_t const q = 1 - par;
            std::vector<int> body(K + 1);
            for (int j = 0; j <= K; j++) body[j] = label();
            bind(sec);
            auto spin = [&](auto& self, int lo, int hi) -> void {
                if (lo == hi) {
                    cond(EQUAL, body[lo], GO, 2 * lo + q);
                    linkL(0, sec);
                } else {
                    int const left = label(), mid = (lo + hi) / 2;
                    cond(LESS, left, GO, 2 * (mid + 1));
                    self(self, mid + 1, hi);
                    bind(left);
                    self(self, lo, mid);
                }
            };
            if (tree) spin(spin, 0, K);
            else {
                for (int j = 0; j <= K; j++) cond(EQUAL, body[j], GO, 2 * j + q);
                linkL(0, sec);
            }
            bind(body[0]);
            linkL(0, final);
            for (int j = 1; j <= K; j++) {
                bind(body[j]);
                w[n++] = 0x600fffff;
                call(addr(j));
                w[n++] = 0x600fffff;
                call(addr(K + 1));
                w[n++] = 0x600fffff;
                linkL(0, next);
            }
        }
        for (int par = 0; par < 2 and !gosel; par++) {
            int const spin = par ? label() : start, end = label();
            bind(spin);
            if (spinStop) cond(EQUAL, final, STOP, 1);
            cond(EQUAL, spin, GO, uint32_t(par));
            w[n++] = 0x600fffff;
            if (!spinStop) cond(EQUAL, final, STOP, 1);
            if (tree) select(select, 1, K, end);
            else
                for (int k = 1; k <= K; k++) {
                    int const next = label();
                    cond(NOTEQUAL, next, CSEL, uint32_t(k));
                    call(addr(k));
                    linkL(0, end);
                    bind(next);
                }
            bind(end);
            w[n++] = 0x600fffff;
            call(addr(K + 1));
            w[n++] = 0x600fffff;
        }
        if (!gosel) linkL(0, start);
        bind(final);
        w[n++] = 0x80000000u;
        w[n++] = 0x80000000u;
        for (auto [i, l] : fix) {
            uint64_t const to = base + 4 * uint64_t(lab[l]);
            w[i] |= uint32_t(to >> 32);
            w[i + 1] = uint32_t(to);
        }
        // command 0: a jump to the loop
        for (int i = 2; i < 12; i++) cmd[i] = 0x60000000;
        cmd[1] = uint32_t(base);
        cmd[0] = 0x20000000u | uint32_t(base >> 32);
        if (dump) {
            printf("loop at %llx (%d words):\n", base, n);
            for (int i = 0; i < n; i++) printf("%s%08x", i % 8 ? " " : (i ? "\n  " : "  "), w[i]);
            printf("\nICB (%d commands, ctl at %llx, data[0][1] at %llx):\n", C, ctlA, data[0][1].gpuAddress);
            for (int k = 0; k < C; k++) {
                printf("  %d:", k);
                for (int i = 0; i < 12; i++) printf(" %08x", cmd[12 * k + i]);
                printf("\n");
            }
            printf("  end: %08x %08x\n", cmd[12 * C], cmd[12 * C + 1]);
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);
        [cb commit];
        usleep(20000);
        // Round trips
        Hist goDone, whole, encodeCost;
        long wrong = 0, wrongRuns = 0, wrongTgs = 0, lost = 0, reencodes = 0, badShape = 0, slotsRewritten = 0, gridWordsWrong = 0;
        std::vector<long> runsWant[2] = {std::vector<long>(K + 1, 0), std::vector<long>(K + 1, 0)};
        std::vector<uint64_t> tgsWant[2] = {std::vector<uint64_t>(K + 1, 0), std::vector<uint64_t>(K + 1, 0)};
        std::vector<uint32_t> want(R), outWant(Nmax);
        std::set<uint32_t> tableWords;
        uint64_t rng = 0x9e3779b97f4a7c15ull;
        long selCount[65] = {};
        uint64_t const t0 = nowNs();
        long k = 1;
        for (; k <= rtt; k++) {
            uint64_t const a0 = nowNs();
            if (reencodeEvery and k % reencodeEvery == 0) {
                // the loop is idle (spinning on go): constraint 1 bound to its other buffer (and, with
                // rpipe, the other kernel), encoded with public API, then post again
                int const c = 1;
                bound[c] ^= 1;
                if (rpipe) variant[c] ^= 1;
                encode(c);
                if (!direct(c, T, 1)) {
                    if (badShape++ < 3) {
                        printf("re-encoded command:");
                        for (int i = 0; i < 12; i++) printf(" %08x", cmd[12 * c + i]);
                        printf("\n");
                    }
                    break;
                }
                tableWords.insert(cmd[12 * c + 3]);
                if (dump and reencodes == 0) {
                    printf("command 1 re-encoded:");
                    for (int i = 0; i < 13; i++) printf(" %08x", cmd[12 * c + i]);
                    printf("\n");
                }
                post(c);
                for (int j = 1; j <= K; j++) returns(j);
                std::atomic_thread_fence(std::memory_order_seq_cst);
                reencodes++;
            }
            int const c = pattern == 0 ? fixedSel : pattern == 1 ? 1 + int((k - 1) % K) : 1 + int(((rng ^= rng << 13, rng ^= rng >> 7, rng ^= rng << 17) >> 33) % K);
            selCount[std::min(c, 64)]++;
            int const b = bound[c], v = variant[c];
            uint32_t* dw = (uint32_t*)data[b][c].contents;
            uint32_t const G = vary ? 1 + uint32_t(k * 2654435761u >> 7) % Gmax : Gmax, N = G * T;
            uint32_t* in = dw + IN;
            for (uint32_t i = 0; i < N; i++) in[i] = uint32_t(k) * 7919u + i + uint32_t(c) * 131u;
            for (uint32_t r = 0; r < R; r++) dw[SLOTS + r] = 0;
            dw[ID] = uint32_t(k);
            dw[NT] = N;
            if (pubgrid) {
                // the grid through public API; Metal writes the launch words (and maybe the slots)
                uint64_t const e0 = nowNs();
                [cmdObj[c] concurrentDispatchThreadgroups:MTLSizeMake(G, 1, 1) threadsPerThreadgroup:MTLSizeMake(T, 1, 1)];
                encodeCost.add(nowNs() - e0);
                if (cmd[12 * c + 11] != 0x80000000u or cmd[12 * c + 12] != 0x80000000u) {
                    if (slotsRewritten++ < 3) printf("  round trip %ld: slots after command %d rewritten to %08x %08x\n", k, c, cmd[12 * c + 11], cmd[12 * c + 12]);
                    returns(c);
                }
                if (!direct(c, T, G) and gridWordsWrong++ < 3) {
                    printf("  round trip %ld: launch words of command %d after the call:", k, c);
                    for (int i = 1; i <= 10; i++) printf(" %08x", cmd[12 * c + i]);
                    printf("\n");
                }
            } else
                dw[ARGS] = G;
            cw[CSEL] = uint32_t(c);
            cw[CID] = uint32_t(k);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            uint64_t const tGo = nowNs();
            go->store(uint32_t(gosel ? 2 * c + (k & 1) : k & 1), std::memory_order_release);
            // expected results, while the GPU runs
            uint32_t const salt = dw[SALT];
            std::fill(want.begin(), want.end(), 0);
            for (uint32_t i = 0; i < N; i++) {
                uint32_t const y = v == 0 ? fA(in[i], uint32_t(k), salt) : fB(in[i], uint32_t(k), salt);
                outWant[i] = y;
                for (uint32_t j = 0; j < atoms; j++) {
                    uint32_t z = (y + j) * 2246822519u;
                    z ^= z >> 15;
                    want[(i + j) % R] = std::max(want[(i + j) % R], z);
                }
            }
            runsWant[b][c]++;
            tgsWant[b][c] += G;
            while (doneW->load(std::memory_order_acquire) != uint32_t(k))
                if (nowNs() - tGo > 1000000000ull) { lost++; break; }
            uint64_t const tDone = nowNs();
            if (lost) break;
            std::atomic_thread_fence(std::memory_order_seq_cst);
            int bad = 0;
            uint32_t const* out = in + Nmax;
            for (uint32_t i = 0; i < N; i++) bad += out[i] != outWant[i];
            for (uint32_t r = 0; r < R; r++) bad += dw[SLOTS + r] != want[r];
            bool const runsBad = dw[RUNS] != uint32_t(runsWant[b][c]), tgsBad = dw[TGS] != uint32_t(tgsWant[b][c]);
            if (bad or runsBad or tgsBad) {
                wrong += bad != 0;
                wrongRuns += runsBad;
                wrongTgs += tgsBad;
                if (wrong + wrongRuns + wrongTgs <= 5)
                    printf("  round trip %ld: constraint %d buffer %d kernel %d, %u threadgroups: %d of %u outputs wrong; runs %u (expected %ld), threadgroups run %u (expected %llu)\n",
                           k, c, b, v, G, bad, N + R, dw[RUNS], runsWant[b][c], dw[TGS], tgsWant[b][c]);
                runsWant[b][c] = dw[RUNS];
                tgsWant[b][c] = dw[TGS];
            }
            goDone.add(tDone - tGo);
            whole.add(nowNs() - a0);
        }
        long const done = k - 1;
        double const secs = (nowNs() - t0) / 1e9;
        // buffers never chosen must not have run
        long strayRuns = 0;
        for (int c = 1; c <= K; c++)
            for (int j = 0; j < 2; j++) {
                uint32_t const* dw = (uint32_t*)data[j][c].contents;
                strayRuns += dw[RUNS] != uint32_t(runsWant[j][c]) or dw[TGS] != uint32_t(tgsWant[j][c]);
            }
        uint32_t const doneCount = cw[DONES];
        // stop: the stop word, then go flipped; the loop takes the final Return
        uint32_t const doneBefore = doneW->load();
        cw[STOP] = 1;
        std::atomic_thread_fence(std::memory_order_seq_cst);
        go->store(uint32_t((done + 1) & 1), std::memory_order_release);
        uint64_t const s0 = nowNs();
        while (cb.status != MTLCommandBufferStatusCompleted and cb.status != MTLCommandBufferStatusError)
            if (nowNs() - s0 > 3000000000ull) { printf("did not stop: status %ld\n", (long)cb.status); _exit(2); }
        printf("stop: status %ld (%s) in %.1f us, error %s; done unchanged %d\n", (long)cb.status, cb.status == MTLCommandBufferStatusCompleted ? "completed" : "error",
               (nowNs() - s0) / 1e3, cb.error ? cb.error.localizedDescription.UTF8String : "none", doneW->load() == doneBefore);
        static const char* const patterns[] = {"fixed", "rr", "rand"};
        printf("K %d sel %s%s %s%s G %u%s T %u R %u atoms %u%s%s:", K, patterns[pattern], pattern ? "" : std::to_string(fixedSel).c_str(), tree ? "tree" : "chain",
               pubgrid ? " pubgrid" : " indirect", Gmax, vary ? " vary" : "", T, R, atoms, spinStop ? " spinstop" : gosel ? " gosel" : "", reencodeEvery ? (rpipe ? " reencode+pipe" : " reencode") : "");
        printf(" sel counts");
        for (int c = 1; c <= std::min(K, 64); c++) printf(" %ld", selCount[c]);
        printf("\n%ld round trips in %.1f s (%.2f us each); go to done: median %.2f us, p99 %.2f us, max %.1f us; whole round trip: median %.2f us, p99 %.2f us\n", done, secs,
               secs * 1e6 / std::max(done, 1L), goDone.q(0.5), goDone.q(0.99), goDone.max / 1e3, whole.q(0.5), whole.q(0.99));
        if (pubgrid)
            printf("pubgrid: concurrentDispatchThreadgroups call median %.3f us, p99 %.3f us, max %.1f us; slots rewritten %ld times, launch words not as expected %ld times\n",
                   encodeCost.q(0.5), encodeCost.q(0.99), encodeCost.max / 1e3, slotsRewritten, gridWordsWrong);
        printf("wrong %ld, runs wrong %ld, threadgroups wrong %ld, buffers with stray runs %ld, lost %ld, done count %u (expected %ld)", wrong, wrongRuns, wrongTgs, strayRuns, lost,
               doneCount, done);
        if (reencodeEvery)
            printf(", re-encodes %ld (bad shape %ld, %zu distinct table words); constraint 1 runs on its buffers: %u and %u", reencodes, badShape, tableWords.size(),
                   ((uint32_t*)data[0][1].contents)[RUNS], ((uint32_t*)data[1][1].contents)[RUNS]);
        printf("\n");
        return wrong or wrongRuns or wrongTgs or strayRuns or lost or badShape or gridWordsWrong or doneCount != uint32_t(done) or cb.status != MTLCommandBufferStatusCompleted;
    }
}
