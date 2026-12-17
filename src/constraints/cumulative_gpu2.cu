#include "constraints/cumulative_gpu2.cuh"

namespace {
    struct Activity {
        gfl::i32 min; // earliest start
        gfl::i32 max; // latest start
        gfl::i32 p;
        gfl::i32 h;
    };
}

// Checks [t1, t2) against the n activities that use the resource, and filters them. Works from the
// initial bounds, not from the ones that other threads are tightening: the result is always the same.
GFL_DEVICE static inline void checkInterval(Activity const* initial, Activity* filtered, gfl::i32 const n,
                                            gfl::i32 const c, gfl::i32 const t1, gfl::i32 const t2,
                                            gfl::MirrorPtr<bool> fail)
{
    using namespace gfl;
    i32 w = 0;
    i32 maxGap = 0;
    for (i32 i = 0; i < n; i += 1) {
        Activity const a = initial[i];
        i32 const ls = max(0, min(a.min + a.p, t2) - max(a.min, t1));
        i32 const rs = max(0, min(a.max + a.p, t2) - max(a.max, t1));
        w += a.h * min(ls, rs);
        maxGap = max(maxGap, a.h * (max(ls, rs) - min(ls, rs)));
    }

    i32 const slack = c * (t2 - t1) - w;
    if (slack < 0) {
        *fail = true;
        return;
    }

    // An activity is filtered only if slack < h * (max(ls, rs) - min(ls, rs)).
    if (slack >= maxGap)
        return;
    for (i32 i = 0; i < n; i += 1) {
        Activity const a = initial[i];
        i32 const ls = max(0, min(a.min + a.p, t2) - max(a.min, t1));
        i32 const rs = max(0, min(a.max + a.p, t2) - max(a.max, t1));
        i32 const avail = slack + a.h * min(ls, rs);
        if (avail < a.h * ls)
            atomicMax_block(&filtered[i].min, t2 - (avail / a.h));
        if (avail < a.h * rs)
            atomicMin_block(&filtered[i].max, t1 + (avail / a.h) - a.p);
    }
}

GFL_GLOBAL void energeticReasoningKernel(gfl::MirrorPtr<CumulativeGPU2::Integers> h,
                                         gfl::MirrorPtr<CumulativeGPU2::Integers> p,
                                         gfl::MirrorPtr<CumulativeGPU2::Integers> order,
                                         gfl::i32 const nbLoads,
                                         gfl::i32 const c,
                                         gfl::MirrorPtr<CumulativeGPU2::StartIntervals> si,
                                         gfl::MirrorPtr<bool> fail)
{
    using namespace gfl;

    __shared__ Activity initial_s[CumulativeGPU2::MaxActivities];  // never modified
    __shared__ Activity filtered_s[CumulativeGPU2::MaxActivities]; // tightened by the threads of the block
    __shared__ bool changed_s[CumulativeGPU2::MaxActivities];

    i32 const n = si->size();
    for (i32 k = threadIdx.x; k < n; k += blockDim.x) {
        i32 const i = order->at(k);
        initial_s[k] = {si->at(i).min, si->at(i).max, p->at(i), h->at(i)};
        filtered_s[k] = initial_s[k];
        changed_s[k] = si->at(i).changed;
    }
    __syncthreads();

    // One work item per candidate interval of each pair (i, j). The items of a thread are
    // nbThreads apart: the intervals of the few activities that changed, which are next to each
    // other in this numbering, go to different threads.
    i32 const nbCandidates = Cumulative::IntervalsPerActivityPair;
    i32 const nbItems = nbCandidates * n * n;
    i32 const nbThreads = gridDim.x * blockDim.x;
    for (i32 item = blockIdx.x * blockDim.x + threadIdx.x; item < nbItems; item += nbThreads) {
        i32 const q = item % nbCandidates;
        i32 const i = item / nbCandidates / n;
        i32 const j = item / nbCandidates % n;
        if (not (changed_s[i] or changed_s[j]))
            continue;

        i32 const esti = initial_s[i].min;
        i32 const lsti = initial_s[i].max;
        i32 const lcti = lsti + initial_s[i].p;
        i32 const estj = initial_s[j].min;
        i32 const ectj = estj + initial_s[j].p;
        i32 const lctj = initial_s[j].max + initial_s[j].p;

        // The candidates to consider (bit q for candidate q): when i or j is fixed, some of them
        // are copies of others.
        u32 mask = 0xfff;
        if (esti == lsti)
            mask &= ~0x0ecu;
        if (ectj == lctj)
            mask &= ~0xe0au;
        if ((mask >> q & 1) == 0)
            continue;

        // Selected with conditions rather than a switch: measurably faster.
        i32 const endi = (q & 1) ? lsti : esti;
        i32 const endj = (q & 1) ? lctj : ectj;
        i32 t1;
        i32 t2;
        if (q < 8) {
            // Cases 1 (q < 4) and 2
            t1 = (q & 2) ? lsti : esti;
            t2 = q < 4 ? endj : estj + lctj - endi;
        }
        else {
            // Case 3
            t1 = esti + lcti - ((q & 2) ? lctj : ectj);
            t2 = endj;
        }
        if (t1 >= t2)
            continue;
        if (*static_cast<bool volatile*>(&*fail)) // overused, as found by another thread
            break;
        checkInterval(initial_s, filtered_s, nbLoads, c, t1, t2, fail);
    }
    __syncthreads();

    if (not *fail) {
        for (i32 k = threadIdx.x; k < nbLoads; k += blockDim.x) {
            i32 const i = order->at(k);
            if (filtered_s[k].min > initial_s[k].min)
                atomicMax(&si->at(i).min, filtered_s[k].min);
            if (filtered_s[k].max < initial_s[k].max)
                atomicMin(&si->at(i).max, filtered_s[k].max);
        }
    }
}

void CumulativeGPU2::post()
{
    for (auto const& v : _x)
        v->propagateOnBoundChange(this);

    // Copy constants data on GPU
    _roRegion.copyToDeviceAsync(_cuStream);

    // No more blocks than needed, and at most BlocksPerProcessor on each multi-processor.
    gfl::u32 const nbItems = Cumulative::IntervalsPerActivityPair * _n * _n;
    gfl::u32 const nbBlocks = std::min(BlocksPerProcessor * _mp, (nbItems + BlockSize - 1) / BlockSize);

    _cuGraph = gfl::capture(_cuStream, [this, nbBlocks]() {
        _ioRegion.copyToDeviceAsync(_cuStream);
        energeticReasoningKernel<<<nbBlocks, BlockSize, 0, _cuStream>>>(_h, _p, _order, _nbLoads, _c, _si, _fail);
        _ioRegion.copyToHostAsync(_cuStream);
    });
}

void CumulativeGPU2::propagate()
{
    *_fail = false;
    for (int i = 0; i < _n; i += 1)
        _si->at(i) = {_x[i]->changed(), _x[i]->min(), _x[i]->max()};

    // Propagation
    cudaError_t const launched = cudaGraphLaunch(_cuGraph, _cuStream);
    gfl::checkOrAbort(launched == cudaSuccess, "CumulativeGPU2: cudaGraphLaunch failed");
    cudaError_t const completed = cudaStreamSynchronize(_cuStream);
    gfl::checkOrAbort(completed == cudaSuccess, "CumulativeGPU2: the kernel failed");

    // Filtering
    if (*_fail)
        failNow();
    for (int i = 0; i < _n; i += 1)
        _x[i]->updateBounds(_si->at(i).min, _si->at(i).max);
}
