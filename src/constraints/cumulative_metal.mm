#import <Metal/Metal.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "constraints/cumulative_metal.hpp"
#include "cumulative_metal_source.hpp" // generated from cumulative_metal.metal by src/CMakeLists.txt

// Keep in sync with cumulative_metal.metal
namespace {
    struct Params {
        int n;
        int c;
        int nbChanged;
        int nbLoads;
    };

    using Activity = Cumulative::Activity;

    // Number of pairs (i, j) with i or j among the nbChanged changed activities
    long nbPairs(long n, long nbChanged)
    {
        long const unchanged = n - nbChanged;
        return n * n - unchanged * unchanged;
    }

    double secondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }
}

CumulativeMetal::Statistics CumulativeMetal::_stats;
long CumulativeMetal::_cpuThreshold = 100000; // measured on an M4

// Created once, at the first use: the GPU, its queue and the compiled kernel.
struct CumulativeMetal::Device {
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLComputePipelineState> kernel = nil;
    id<MTLSharedEvent> done = nil;
    uint64_t lastLaunch = 0;
    bool timing = false;

    Device()
    {
        @autoreleasepool {
            NSError* error = nil;
            device = MTLCreateSystemDefaultDevice();
            if (device == nil)
                return;
            queue = [device newCommandQueue];
            done = [device newSharedEvent];
            NSString* source = [NSString stringWithUTF8String:CumulativeMetalSource];
            id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
            if (library == nil) {
                fprintf(stderr, "CumulativeMetal: %s\n", error.localizedDescription.UTF8String);
                return;
            }
            id<MTLFunction> function = [library newFunctionWithName:@"energeticReasoning"];
            kernel = [device newComputePipelineStateWithFunction:function error:&error];
            if (kernel == nil)
                fprintf(stderr, "CumulativeMetal: %s\n", error.localizedDescription.UTF8String);
        }
        timing = getenv("MINICPP_METAL_STATS") != nullptr;
        char const* threshold = getenv("MINICPP_METAL_THRESHOLD");
        if (threshold != nullptr)
            _cpuThreshold = atol(threshold);
    }

    ~Device()
    {
        if (timing)
            fprintf(stderr, "CumulativeMetal: %ld GPU launches (wait %.3fs, busy %.3fs), %ld CPU propagations (%.3fs)\n",
                    _stats.gpuLaunches, _stats.gpuWait, _stats.gpuBusy, _stats.cpuPropagations, _stats.cpuTime);
    }

    static Device& get()
    {
        static Device theDevice;
        return theDevice;
    }
};

// In unified memory: the CPU and the GPU use the same bytes, nothing is ever copied.
struct CumulativeMetal::Buffers {
    id<MTLBuffer> params = nil;
    id<MTLBuffer> activities = nil;
    id<MTLBuffer> loads = nil;
    id<MTLBuffer> newMin = nil;
    id<MTLBuffer> newMax = nil;
    id<MTLBuffer> fail = nil;
    Params* paramsPtr = nullptr;
    Activity* activitiesPtr = nullptr;
    Activity* loadsPtr = nullptr;
    int* newMinPtr = nullptr;
    int* newMaxPtr = nullptr;
    int* failPtr = nullptr;

    Buffers(id<MTLDevice> device, int n)
    {
        MTLResourceOptions const options = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        params = [device newBufferWithLength:sizeof(Params) options:options];
        activities = [device newBufferWithLength:n * sizeof(Activity) options:options];
        loads = [device newBufferWithLength:n * sizeof(Activity) options:options];
        newMin = [device newBufferWithLength:n * sizeof(int) options:options];
        newMax = [device newBufferWithLength:n * sizeof(int) options:options];
        fail = [device newBufferWithLength:sizeof(int) options:options];
        paramsPtr = static_cast<Params*>(params.contents);
        activitiesPtr = static_cast<Activity*>(activities.contents);
        loadsPtr = static_cast<Activity*>(loads.contents);
        newMinPtr = static_cast<int*>(newMin.contents);
        newMaxPtr = static_cast<int*>(newMax.contents);
        failPtr = static_cast<int*>(fail.contents);
    }
};

bool CumulativeMetal::available()
{
    return Device::get().kernel != nil;
}

void CumulativeMetal::setCpuThreshold(long steps)
{
    Device::get(); // reads the environment first, so that this call prevails
    _cpuThreshold = steps;
}

CumulativeMetal::Statistics const& CumulativeMetal::statistics()
{
    return _stats;
}

CumulativeMetal::CumulativeMetal(std::vector<var<int>::Ptr> x, std::vector<int> const& p,
                                 std::vector<int> const& h, int c)
    : Constraint(x[0]->getSolver()), _n(x.size()), _x(std::move(x)), _p(p), _h(h), _c(c)
{
    assert(_p.size() == _x.size());
    assert(_h.size() == _x.size());
    for (int i = 0; i < _n; i += 1) {
        if (_p[i] > 0 and _h[i] > 0)
            _loads.push_back(i);
    }
    _buffers = std::make_unique<Buffers>(Device::get().device, _n);
    setPriority(CLOW);
}

CumulativeMetal::~CumulativeMetal() = default;

void CumulativeMetal::post()
{
    for (auto const& v : _x)
        v->propagateOnBoundChange(this);
}

// Fills the buffers, the changed activities first. Returns the number of changed activities.
int CumulativeMetal::loadActivities()
{
    Activity* const acts = _buffers->activitiesPtr;
    int nbChanged = 0;
    for (int i = 0; i < _n; i += 1) {
        if (_x[i]->changed()) {
            acts[nbChanged] = {_x[i]->min(), _x[i]->max(), _p[i], _h[i]};
            nbChanged += 1;
        }
    }
    int next = nbChanged;
    for (int i = 0; i < _n; i += 1) {
        if (not _x[i]->changed()) {
            acts[next] = {_x[i]->min(), _x[i]->max(), _p[i], _h[i]};
            next += 1;
        }
    }
    int const nbLoads = static_cast<int>(_loads.size());
    for (int k = 0; k < nbLoads; k += 1) {
        int const i = _loads[k];
        int const est = _x[i]->min();
        int const lst = _x[i]->max();
        _buffers->loadsPtr[k] = {est, lst, _p[i], _h[i]};
        _buffers->newMinPtr[k] = est;
        _buffers->newMaxPtr[k] = lst;
    }
    *_buffers->paramsPtr = {_n, _c, nbChanged, nbLoads};
    *_buffers->failPtr = 0;
    return nbChanged;
}

// Aborts if the GPU cannot run the kernel: a bug in the kernel or a driver problem, and never an
// overused resource, which the kernel reports in the fail buffer.
void CumulativeMetal::runOnGPU(int nbChanged)
{
    Device& gpu = Device::get();
    @autoreleasepool {
        auto const start = std::chrono::steady_clock::now();
        id<MTLCommandBuffer> commands = [gpu.queue commandBufferWithUnretainedReferences];
        id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
        [encoder setComputePipelineState:gpu.kernel];
        [encoder setBuffer:_buffers->params offset:0 atIndex:0];
        [encoder setBuffer:_buffers->activities offset:0 atIndex:1];
        [encoder setBuffer:_buffers->loads offset:0 atIndex:2];
        [encoder setBuffer:_buffers->newMin offset:0 atIndex:3];
        [encoder setBuffer:_buffers->newMax offset:0 atIndex:4];
        [encoder setBuffer:_buffers->fail offset:0 atIndex:5];
        NSUInteger const width = gpu.kernel.threadExecutionWidth;
        [encoder dispatchThreads:MTLSizeMake(nbPairs(_n, nbChanged), 1, 1)
           threadsPerThreadgroup:MTLSizeMake(width, 1, 1)];
        [encoder endEncoding];
        // Polling this event notices the completion sooner than waitUntilCompleted: about 70us
        // rather than 120us for a whole launch on an M4.
        gpu.lastLaunch += 1;
        [commands encodeSignalEvent:gpu.done value:gpu.lastLaunch];
        [commands commit];
        while (gpu.done.signaledValue < gpu.lastLaunch) {
            // The event may never be signaled after an error.
            if (commands.status == MTLCommandBufferStatusError) {
                fprintf(stderr, "CumulativeMetal: %s\n", commands.error.localizedDescription.UTF8String);
                abort();
            }
        }
        _stats.gpuLaunches += 1;
        _stats.gpuWait += secondsSince(start);
        if (gpu.timing) {
            [commands waitUntilCompleted]; // the GPU times are known only then
            _stats.gpuBusy += commands.GPUEndTime - commands.GPUStartTime;
        }
    }
}

// The same computation on the CPU, on the same buffers.
void CumulativeMetal::runOnCPU(int nbChanged)
{
    int const nbLoads = static_cast<int>(_loads.size());
    bool const ok = Cumulative::energeticReasoning(_buffers->activitiesPtr, _n, nbChanged,
                                                   _buffers->loadsPtr, nbLoads, _c,
                                                   _buffers->newMinPtr, _buffers->newMaxPtr);
    if (not ok)
        *_buffers->failPtr = 1;
}

void CumulativeMetal::propagate()
{
    int const nbChanged = loadActivities();
    long const steps = nbPairs(_n, nbChanged) * static_cast<long>(_loads.size());
    if (nbChanged == 0)
        return;
    if (steps > _cpuThreshold)
        runOnGPU(nbChanged);
    else {
        auto const start = std::chrono::steady_clock::now();
        runOnCPU(nbChanged);
        _stats.cpuPropagations += 1;
        _stats.cpuTime += secondsSince(start);
    }
    if (*_buffers->failPtr != 0)
        failNow();
    // In the order of the activities, as Cumulative does: it determines the order in which the
    // other constraints are scheduled.
    int const nbLoads = static_cast<int>(_loads.size());
    for (int k = 0; k < nbLoads; k += 1)
        _x[_loads[k]]->updateBounds(_buffers->newMinPtr[k], _buffers->newMaxPtr[k]);
}
