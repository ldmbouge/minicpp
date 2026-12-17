#pragma once

#include "core/varitf.hpp"
#include "core/constraint.hpp"
#include "constraints/cumulative.hpp"
#include "gfl/Types.hpp"
#include "gfl/Memory.hpp"
#include "gfl/Arrays.hpp"
#include "gfl/CudaUtils.hpp"

/**
 * @brief Cumulative resource, with Energetic Reasoning computed on the GPU by a single kernel.
 *
 * Same propagation as CumulativeGPU (cumulative_gpu.cuh). There, a first kernel writes the relevant
 * intervals to a vector that a second one reads. Here, each thread computes the intervals it checks:
 * one launch instead of two, and no shared counter for the threads to contend on.
 */
class CumulativeGPU2 : public Constraint {
public:
    static constexpr gfl::i32 BlockSize = 128;
    static constexpr gfl::u32 BlocksPerProcessor = 2;
    static constexpr gfl::i32 MaxActivities = 128; // sizes the arrays in shared memory
    using Domain = Cumulative::Domain;
    using Integers = gfl::MirrorArray<gfl::i32>;
    using StartIntervals = gfl::MirrorArray<Domain>;

private:
    gfl::i32 _n;
    std::vector<var<int>::Ptr> _x;
    gfl::MirrorPtr<Integers> _p;
    gfl::MirrorPtr<Integers> _h;
    gfl::MirrorPtr<Integers> _order; // the activities, the ones that use the resource (p > 0, h > 0) first
    gfl::i32 _nbLoads;               // how many activities use the resource
    gfl::i32 _c;
    gfl::MirrorPtr<StartIntervals> _si;
    gfl::MirrorPtr<bool> _fail;

    gfl::MirrorPool _mPool;
    gfl::MirrorRegion _roRegion;
    gfl::MirrorRegion _ioRegion;

    gfl::u32 _mp; // How many multi-processors
    cudaStream_t _cuStream; // a GPU queue to offload work
    cudaGraphExec_t _cuGraph; // The executable kernel graph

public:
    template<typename Container>
    CumulativeGPU2(Container& x, std::vector<int> const& p, std::vector<int> const& h, int c) :
        Constraint(x[0]->getSolver()), _n(x.size()), _x(x.begin(),x.end()), _c(c)
    {
        assert(p.size() == x.size());
        assert(h.size() == x.size());
        gfl::checkOrAbort(_n <= MaxActivities, "CumulativeGPU2: more than MaxActivities (128) activities");

        std::vector<int> order;
        for (int i = 0; i < _n; i += 1) {
            if (p[i] > 0 and h[i] > 0)
                order.push_back(i);
        }
        _nbLoads = order.size();
        for (int i = 0; i < _n; i += 1) {
            if (p[i] == 0 or h[i] == 0)
                order.push_back(i);
        }

        _roRegion = _mPool.record([this]() {
            _p = _mPool.make<Integers>(_mPool, _n);
            _h = _mPool.make<Integers>(_mPool, _n);
            _order = _mPool.make<Integers>(_mPool, _n);
        });

        _ioRegion = _mPool.record([this]() {
            _si = _mPool.make<StartIntervals>(_mPool, _n);
            _fail = _mPool.make<bool>();
        });

        _p->loadFrom(p);
        _h->loadFrom(h);
        _order->loadFrom(order);

        // CUDA initialization
        int device;
        cudaGetDevice(&device);
        cudaDeviceProp cuProp;
        cudaGetDeviceProperties(&cuProp, device);
        _mp = cuProp.multiProcessorCount;
        cudaStreamCreate(&_cuStream);
        setPriority(CLOW);
    }

    void post() override;
    void propagate() override;
};
