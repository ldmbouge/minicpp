#pragma once

#include <memory>
#include <vector>
#include "core/constraint.hpp"
#include "core/intvar.hpp"
#include "constraints/cumulative.hpp"

// Energetic Reasoning on an Apple GPU: the Metal counterpart of cumulative_gpu.cuh.
// Plain C++ header: everything that needs Objective-C or Metal is in cumulative_metal.mm,
// and the kernel is in cumulative_metal.metal.

/**
 * @brief Cumulative resource, with Energetic Reasoning computed on the GPU through Metal.
 *
 * Computes the same bounds as Cumulative. Small propagations, for which launching the GPU
 * costs more than the work itself, are computed on the CPU (see setCpuThreshold).
 */
class CumulativeMetal : public Constraint {
public:
    /**
     * @brief Counters over all the instances, to evaluate the propagator.
     */
    struct Statistics {
        long gpuLaunches = 0;     ///< propagations computed on the GPU
        long cpuPropagations = 0; ///< propagations computed on the CPU
        double cpuTime = 0;       ///< seconds spent in these
        double gpuWait = 0;       ///< seconds from launch to completion, seen from the CPU
        double gpuBusy = 0;       ///< seconds the GPU spent executing (only with MINICPP_METAL_STATS)
    };

private:
    struct Device; // Metal objects shared by all the instances
    struct Buffers; // Metal objects of one instance

    int const _n;
    std::vector<var<int>::Ptr> _x;
    std::vector<int> const _p;
    std::vector<int> const _h;
    int const _c;
    std::vector<int> _loads; // activities that use the resource: the only ones it can filter
    std::unique_ptr<Buffers> _buffers;

    static Statistics _stats;
    static long _cpuThreshold;

    int loadActivities();
    void runOnGPU(int nbChanged);
    void runOnCPU(int nbChanged);

public:
    CumulativeMetal(std::vector<var<int>::Ptr> x, std::vector<int> const& p, std::vector<int> const& h, int c);
    template<typename Vars>
    CumulativeMetal(Vars& x, std::vector<int> const& p, std::vector<int> const& h, int c)
        : CumulativeMetal(std::vector<var<int>::Ptr>(x.begin(), x.end()), p, h, c) {}
    ~CumulativeMetal();
    void post() override;
    void propagate() override;

    /**
     * @brief Whether this machine has a usable Metal GPU.
     */
    static bool available();

    /**
     * @brief Propagations of at most this many steps (one step: a pair of activities that
     * define intervals, and an activity that uses the resource) run on the CPU. 0 sends everything to the GPU. The environment variable MINICPP_METAL_THRESHOLD sets it too.
     */
    static void setCpuThreshold(long steps);
    static Statistics const& statistics();
};
