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

        // The candidate intervals are built from the starts of i and the ends of j. Candidate q is
        // in case kind, and takes value a of its first set and value b of its second. A fixed activity
        // has one start (or end) instead of two, and its pairs give fewer intervals.
        // Selections rather than arrays, which CUDA would put in local memory.
        auto start = [=](i32 k) { return k == 0 ? esti : lsti; };
        i32 const nbStarts = esti == lsti ? 1 : 2;
        auto end = [=](i32 k) { return k == 0 ? ectj : lctj; };
        i32 const nbEnds = ectj == lctj ? 1 : 2;
        i32 const kind = q / 4; // case 1, 2 or 3 as 0, 1 or 2
        i32 const a = q / 2 % 2;
        i32 const b = q % 2;
        i32 const nbA = kind == 2 ? nbEnds : nbStarts;
        i32 const nbB = kind == 1 ? nbStarts : nbEnds;
        if (a >= nbA or b >= nbB)
            continue;
        // Case 1: (start(a), end(b)). Case 2: (start(a), estj + lctj - start(b)).
        // Case 3: (esti + lcti - end(a), end(b)).
        i32 const t1 = kind == 2 ? esti + lcti - end(a) : start(a);
        i32 const t2 = kind == 1 ? estj + lctj - start(b) : end(b);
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
