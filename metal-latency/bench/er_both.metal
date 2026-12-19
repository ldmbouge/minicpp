// Energetic Reasoning kernel of CumulativeMetal (cumulative_metal.mm).
// The build embeds this file in the library as a string, compiled at run time by Metal:
// the offline Metal compiler comes only with the full Xcode.

#include <metal_stdlib>
using namespace metal;

// Keep in sync with cumulative_metal.mm
struct Params {
    int n;         // number of activities
    int c;         // capacity
    int nbChanged; // the first nbChanged activities are the ones that changed
    int nbLoads;   // number of activities that use the resource
};

struct Activity {
    int est;
    int lst;
    int p;
    int h;
};

// The pairs (i, j) with i or j changed, numbered from 0. The changed activities come first, so
// these are the first nbChanged rows, followed by the first nbChanged columns of the other rows.
static int2 pairOf(int idx, int n, int nbChanged)
{
    int const full = nbChanged * n;
    if (idx < full)
        return int2(idx / n, idx % n);
    int const rest = idx - full;
    return int2(nbChanged + rest / nbChanged, rest % nbChanged);
}

// Appends [t1, t2) to intervals if it is not empty.
static void add(thread int2* intervals, thread int& nbIntervals, int2 interval)
{
    if (interval.x < interval.y) {
        intervals[nbIntervals] = interval;
        nbIntervals += 1;
    }
}

// One thread per pair: computes its relevant intervals, and checks each of them.
// Merges calcRiKernel and updateSiKernel of cumulative_gpu.cu: there is no vector of intervals
// to fill, hence no barrier between two kernels.
// acts has all the activities, loads only the ones that use the resource (p > 0 and h > 0): the
// others define intervals, but have no energy and are never filtered. newMin and newMax are
// indexed like loads.
kernel void energeticReasoning(constant Params& params      [[buffer(0)]],
                               device Activity const* acts  [[buffer(1)]],
                               device Activity const* loads [[buffer(2)]],
                               device atomic_int* newMin    [[buffer(3)]],
                               device atomic_int* newMax    [[buffer(4)]],
                               device atomic_int* fail      [[buffer(5)]],
                               uint idx                     [[thread_position_in_grid]])
{
    int const c = params.c;
    int const nbLoads = params.nbLoads;
    int2 const ij = pairOf(int(idx), params.n, params.nbChanged);
    Activity const ai = acts[ij.x];
    Activity const aj = acts[ij.y];

    int const esti = ai.est;
    int const lsti = ai.lst;
    int const lcti = lsti + ai.p;
    int const estj = aj.est;
    int const ectj = estj + aj.p;
    int const lctj = aj.lst + aj.p;

    // The candidate intervals are built from the starts of i and the ends of j. A fixed activity
    // has one start (or end) instead of two, and its pairs give fewer intervals.
    int const starts[2] = {esti, lsti};
    int const nbStarts = esti == lsti ? 1 : 2;
    int const ends[2] = {ectj, lctj};
    int const nbEnds = ectj == lctj ? 1 : 2;

    // Valid intervals first, so that the threads of a SIMD group work in step.
    int2 intervals[12];
    int nbIntervals = 0;
    // Case 1
    for (int a = 0; a < nbStarts; a += 1) {
        for (int b = 0; b < nbEnds; b += 1) {
            add(intervals, nbIntervals, int2(starts[a], ends[b]));
        }
    }
    // Case 2
    for (int a = 0; a < nbStarts; a += 1) {
        for (int b = 0; b < nbStarts; b += 1) {
            add(intervals, nbIntervals, int2(starts[a], estj + lctj - starts[b]));
        }
    }
    // Case 3
    for (int a = 0; a < nbEnds; a += 1) {
        for (int b = 0; b < nbEnds; b += 1) {
            add(intervals, nbIntervals, int2(esti + lcti - ends[a], ends[b]));
        }
    }

    for (int k = 0; k < nbIntervals; k += 1) {
        if (atomic_load_explicit(fail, memory_order_relaxed) != 0)
            return;
        int const t1 = intervals[k].x;
        int const t2 = intervals[k].y;
        int w = 0;
        int maxGap = 0;
        for (int i = 0; i < nbLoads; i += 1) {
            Activity const a = loads[i];
            int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
            int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
            int const mi = min(ls, rs);
            w += a.h * mi;
            maxGap = max(maxGap, a.h * (max(ls, rs) - mi));
        }
        int const slack = c * (t2 - t1) - w;
        if (slack < 0) {
            atomic_store_explicit(fail, 1, memory_order_relaxed);
            return;
        }
        // An activity is filtered only if slack < h * (max(ls, rs) - min(ls, rs)).
        if (slack >= maxGap)
            continue;
        for (int i = 0; i < nbLoads; i += 1) {
            Activity const a = loads[i];
            int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
            int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
            int const avail = slack + a.h * min(ls, rs);
            if (avail < a.h * ls) {
                int const bound = t2 - avail / a.h;
                if (bound > atomic_load_explicit(&newMin[i], memory_order_relaxed))
                    atomic_fetch_max_explicit(&newMin[i], bound, memory_order_relaxed);
            }
            if (avail < a.h * rs) {
                int const bound = t1 + avail / a.h - a.p;
                if (bound < atomic_load_explicit(&newMax[i], memory_order_relaxed))
                    atomic_fetch_min_explicit(&newMax[i], bound, memory_order_relaxed);
            }
        }
    }
}

// One SIMD group (32 lanes) per pair: the lanes split the loads and reduce.
kernel void energeticReasoningSimd(constant Params& params      [[buffer(0)]],
                               device Activity const* acts  [[buffer(1)]],
                               device Activity const* loads [[buffer(2)]],
                               device atomic_int* newMin    [[buffer(3)]],
                               device atomic_int* newMax    [[buffer(4)]],
                               device atomic_int* fail      [[buffer(5)]],
                               uint gid                     [[thread_position_in_grid]],
                               uint lane                    [[thread_index_in_simdgroup]])
{
    int const c = params.c;
    int const nbLoads = params.nbLoads;
    int2 const ij = pairOf(int(gid / 32), params.n, params.nbChanged);
    Activity const ai = acts[ij.x];
    Activity const aj = acts[ij.y];
    int const esti = ai.est, lsti = ai.lst, lcti = lsti + ai.p;
    int const estj = aj.est, ectj = estj + aj.p, lctj = aj.lst + aj.p;
    int const starts[2] = {esti, lsti};
    int const nbStarts = esti == lsti ? 1 : 2;
    int const ends[2] = {ectj, lctj};
    int const nbEnds = ectj == lctj ? 1 : 2;
    int2 intervals[12];
    int nbIntervals = 0;
    for (int a = 0; a < nbStarts; a += 1) for (int b = 0; b < nbEnds; b += 1) add(intervals, nbIntervals, int2(starts[a], ends[b]));
    for (int a = 0; a < nbStarts; a += 1) for (int b = 0; b < nbStarts; b += 1) add(intervals, nbIntervals, int2(starts[a], estj + lctj - starts[b]));
    for (int a = 0; a < nbEnds; a += 1) for (int b = 0; b < nbEnds; b += 1) add(intervals, nbIntervals, int2(esti + lcti - ends[a], ends[b]));
    for (int k = 0; k < nbIntervals; k += 1) {
        int const t1 = intervals[k].x;
        int const t2 = intervals[k].y;
        int w = 0;
        int maxGap = 0;
        for (int i = int(lane); i < nbLoads; i += 32) {
            Activity const a = loads[i];
            int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
            int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
            int const mi = min(ls, rs);
            w += a.h * mi;
            maxGap = max(maxGap, a.h * (max(ls, rs) - mi));
        }
        w = simd_sum(w);
        maxGap = simd_max(maxGap);
        int const slack = c * (t2 - t1) - w;
        if (slack < 0) {
            if (lane == 0) atomic_store_explicit(fail, 1, memory_order_relaxed);
            return;
        }
        if (slack >= maxGap)
            continue;
        for (int i = int(lane); i < nbLoads; i += 32) {
            Activity const a = loads[i];
            int const ls = max(0, min(a.est + a.p, t2) - max(a.est, t1));
            int const rs = max(0, min(a.lst + a.p, t2) - max(a.lst, t1));
            int const avail = slack + a.h * min(ls, rs);
            if (avail < a.h * ls) {
                int const bound = t2 - avail / a.h;
                if (bound > atomic_load_explicit(&newMin[i], memory_order_relaxed))
                    atomic_fetch_max_explicit(&newMin[i], bound, memory_order_relaxed);
            }
            if (avail < a.h * rs) {
                int const bound = t1 + avail / a.h - a.p;
                if (bound < atomic_load_explicit(&newMax[i], memory_order_relaxed))
                    atomic_fetch_min_explicit(&newMax[i], bound, memory_order_relaxed);
            }
        }
    }
}
