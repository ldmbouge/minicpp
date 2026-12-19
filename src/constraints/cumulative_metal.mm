#import <Metal/Metal.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <objc/message.h>
#include <thread>
#include <vector>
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

    // The GPU loop's mailbox
    struct LoopControl {
        std::atomic<uint32_t> go;
        std::atomic<uint32_t> stop;
        std::atomic<uint32_t> ticket;
        std::atomic<uint32_t> done;
    };

    using Activity = Cumulative::Activity;

    // Blocks of the GPU's compute control stream (Mesa src/asahi/genxml/cmdbuf.xml, CDM; the
    // conditional link is PowerVR's STREAM_LINK0, see metal-latency/NOTES.md), written at words.
    struct ControlStream {
        uint32_t* words;
        uint64_t gpu; // GPU address of words[0]
        int n = 0;

        uint64_t here() const { return gpu + 4 * uint64_t(n); }
        void put(uint32_t word) { words[n++] = word; }
        // Barriers. Mesa puts one after every dispatch (agx_cdm_barrier, 600fffff), and before the
        // write of a flag the CPU polls while the commands still run (hk_queue_write), so that the
        // CPU sees all that was written before the flag. Metal's, for a barrier with
        // MTL4VisibilityOptionResourceAlias, does it too, and costs less; but the GPU then runs a
        // command with what it read of it before, unless a barrier with bit 11 comes between (as
        // Metal's after the helper that writes an indirect command buffer's arguments, 60000960):
        // after go, when the CPU has set the command and its parameters (metal-latency/NOTES.md).
        void barrier() { put(0x600201fe); }
        void barrierAfterGo() { put(0x600209fe); }
        void link(uint64_t target) { put(0x20000000u | uint32_t(target >> 32)); put(uint32_t(target)); }
        // A link with return: the target runs until a Stream Return, then the block after this one
        void call(uint64_t target) { put(0x30000000u | uint32_t(target >> 32)); put(uint32_t(target)); }
        // Taken if (the 32-bit word at address) == value (compare 2), or != value (compare 5)
        void linkIf(uint64_t target, uint64_t address, uint32_t compare, uint32_t value)
        {
            put(0x28000000u | compare << 24 | uint32_t(target >> 32));
            put(uint32_t(target));
            put(uint32_t(address));
            put(uint32_t(address >> 32));
            put(value);
        }
        void streamReturn() { put(0x80000000u); put(0x80000000u); }
    };
    uint32_t const equal = 2;
    uint32_t const notEqual = 5;

    // The high part of the GPU address Metal calls for an indirect command buffer whose commands
    // start at the low part lo: from Metal's Stream Link with return (30000000 | high, lo), in a
    // region of this process with tag 100 (Metal's compute stream). Read only; 0 if not found.
    uint32_t findCallHigh(uint32_t lo)
    {
        mach_vm_address_t address = 0;
        std::vector<uint32_t> w;
        for (;;) {
            mach_vm_size_t size = 0;
            vm_region_extended_info_data_t info;
            mach_msg_type_number_t count = VM_REGION_EXTENDED_INFO_COUNT;
            mach_port_t object;
            if (mach_vm_region(mach_task_self(), &address, &size, VM_REGION_EXTENDED_INFO, (vm_region_info_t)&info, &count, &object) != KERN_SUCCESS)
                return 0;
            if (info.user_tag == 100 and (info.protection & VM_PROT_READ) and size <= (4u << 20)) {
                w.resize(size / 4);
                mach_vm_size_t got = 0;
                if (mach_vm_read_overwrite(mach_task_self(), address, size, (mach_vm_address_t)w.data(), &got) == KERN_SUCCESS) {
                    for (size_t i = 0; i + 1 < got / 4; i += 1) {
                        if ((w[i] & 0xffff0000u) == 0x30000000u and (w[i] & 0xffff) != 0 and w[i + 1] == lo)
                            return w[i] & 0xffff;
                    }
                }
            }
            address += size;
        }
    }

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
    // The GPU loop (MINICPP_METAL_LOOP=1): one command buffer, committed once, that executes an
    // indirect command buffer (icb) of 3 compute commands. Metal calls the first, which is made a
    // link to loop, a buffer of ours where the GPU, again and again with no firmware step, waits
    // for go, calls the work command, then the done command (done = ticket), and links back. A
    // launch: the CPU encodes the work command with public API (the kernel on the constraint's
    // buffers and number of pairs), writes the ticket, flips go, and waits until done is the
    // ticket: ~5us plus the kernel, rather than ~70us. We write only control blocks
    // (ControlStream): in icb, the link of the first command and a Stream Return after the other
    // two, so that the loop can call each alone; and the loop. Every constraint's buffers are in
    // the loop's residency set.
    static int const nbCommands = 3; // 0: the link to loop; 1: done; 2: the work
    id<MTLCommandBuffer> loopCommands = nil;
    id<MTLComputePipelineState> loopKernel = nil; // kernel, for an indirect command buffer
    id<MTLResidencySet> residency = nil;
    id<MTLIndirectCommandBuffer> icb = nil;
    id<MTLIndirectComputeCommand> work = nil;
    id<MTLBuffer> control = nil;
    id<MTLBuffer> loop = nil;
    uint32_t* commands = nullptr; // icb's commands in memory: 12 words each
    uint64_t commandsGpu = 0;     // their GPU address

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
            char const* loop = getenv("MINICPP_METAL_LOOP");
            if (kernel != nil and loop != nullptr and atoi(loop) != 0 and not startLoop(library)) {
                fprintf(stderr, "CumulativeMetal: Metal's indirect command buffer is not as expected, no GPU loop\n");
                loopCommands = nil; // never committed
                residency = nil;
            }
        }
        timing = getenv("MINICPP_METAL_STATS") != nullptr;
        char const* threshold = getenv("MINICPP_METAL_THRESHOLD");
        if (threshold != nullptr)
            _cpuThreshold = atol(threshold);
    }

    // Finds icb's commands, from its private buffer (privateICBuffer): a header (word 1: the
    // number of commands; words 6 and 7: the commands' offset and size), ffffffff ffffffff, then
    // per command a barrier slot (60000000), the launch (10 words) and a barrier slot, and a Stream
    // Return after the last (measured on an M4 with macOS 27.2). Returns the commands' low GPU
    // address, or 0 if icb is not as expected.
    uint64_t findCommands()
    {
        SEL const getter = sel_registerName("privateICBuffer");
        if (not [icb respondsToSelector:getter])
            return 0;
        id<MTLBuffer> memory = ((id (*)(id, SEL))objc_msgSend)(icb, getter);
        uint32_t* const header = memory == nil ? nullptr : static_cast<uint32_t*>(memory.contents);
        if (header == nullptr or header[1] != uint32_t(nbCommands) or header[7] != 48 or header[6] % 4 != 0 or header[6] < 16)
            return 0;
        commands = header + header[6] / 4;
        if (commands[-2] != 0xffffffffu or commands[-1] != 0xffffffffu or commands[12 * nbCommands] != 0x80000000u)
            return 0;
        for (int k = 0; k < nbCommands; k += 1) {
            if (commands[12 * k] != 0x60000000u or commands[12 * k + 11] != 0x60000000u)
                return 0;
        }
        return memory.gpuAddress + header[6];
    }

    // Command k alone: called one word in, at its launch, it ends with the Stream Return in the
    // barrier slots after it. Metal writes the first of these when it encodes the command.
    uint64_t command(int k) const { return commandsGpu + 48 * uint64_t(k) + 4; }
    void setReturn(int k)
    {
        commands[12 * k + 11] = 0x80000000u;
        commands[12 * k + 12] = 0x80000000u;
    }

    bool startLoop(id<MTLLibrary> library)
    {
        NSError* error = nil;
        MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
        descriptor.supportIndirectCommandBuffers = YES;
        descriptor.computeFunction = [library newFunctionWithName:@"energeticReasoning"];
        loopKernel = [device newComputePipelineStateWithDescriptor:descriptor options:0 reflection:nil error:&error];
        descriptor.computeFunction = [library newFunctionWithName:@"loopDone"];
        id<MTLComputePipelineState> doneKernel = [device newComputePipelineStateWithDescriptor:descriptor options:0 reflection:nil error:&error];
        residency = [device newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&error];
        if (loopKernel == nil or doneKernel == nil or residency == nil)
            return false;
        MTLResourceOptions const options = MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked;
        control = [device newBufferWithLength:sizeof(LoopControl) options:options];
        loop = [device newBufferWithLength:256 options:options];
        memset(control.contents, 0, sizeof(LoopControl));
        MTLIndirectCommandBufferDescriptor* icbDescriptor = [MTLIndirectCommandBufferDescriptor new];
        icbDescriptor.commandTypes = MTLIndirectCommandTypeConcurrentDispatch | MTLIndirectCommandTypeConcurrentDispatchThreads;
        icbDescriptor.inheritBuffers = NO;
        icbDescriptor.inheritPipelineState = NO;
        icbDescriptor.maxKernelBufferBindCount = 6;
        icb = [device newIndirectCommandBufferWithDescriptor:icbDescriptor maxCommandCount:nbCommands options:MTLResourceStorageModeShared];
        if (icb == nil)
            return false;
        for (int k = 0; k < nbCommands; k += 1) {
            id<MTLIndirectComputeCommand> command = [icb indirectComputeCommandAtIndex:k];
            [command setComputePipelineState:doneKernel];
            [command setKernelBuffer:control offset:0 atIndex:0];
            [command concurrentDispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
        }
        uint64_t const commandsLow = findCommands();
        if (commandsLow == 0 or (commandsLow >> 32) != 0)
            return false;
        loopCommands = [queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder = [loopCommands computeCommandEncoder];
        [encoder useResource:icb usage:MTLResourceUsageRead];
        [encoder executeCommandsInBuffer:icb withRange:NSMakeRange(0, nbCommands)];
        [encoder endEncoding];
        uint32_t const high = findCallHigh(uint32_t(commandsLow));
        if (high == 0)
            return false;
        commandsGpu = (uint64_t(high) << 32) | commandsLow;

        // The loop: two sections, one per parity of go (which only the CPU writes); in each, a
        // conditional link to itself while go is the previous launch's parity, the stop, then the
        // work and done.
        uint64_t const mailbox = control.gpuAddress;
        uint64_t const go = mailbox + 0, stop = mailbox + 4;
        ControlStream stream{static_cast<uint32_t*>(loop.contents), loop.gpuAddress};
        uint64_t const exit = stream.here();
        stream.streamReturn(); // back to Metal's stream, after executeCommandsInBuffer
        uint64_t const start = stream.here();
        for (uint32_t parity = 0; parity < 2; parity += 1) {
            stream.linkIf(stream.here(), go, equal, parity);
            stream.linkIf(exit, stop, notEqual, 0);
            stream.barrierAfterGo();
            stream.call(command(2));
            stream.barrier();
            stream.call(command(1));
            stream.barrier();
        }
        stream.link(start);
        for (int k = 1; k < nbCommands; k += 1)
            setReturn(k);
        work = [icb indirectComputeCommandAtIndex:2];
        [work setComputePipelineState:loopKernel];
        commands[0] = 0x20000000u | uint32_t(start >> 32);
        commands[1] = uint32_t(start);
        for (id<MTLAllocation> allocation : {(id<MTLAllocation>)control, (id<MTLAllocation>)loop, (id<MTLAllocation>)icb})
            [residency addAllocation:allocation];
        [residency commit];
        [queue addResidencySet:residency];
        std::atomic_thread_fence(std::memory_order_seq_cst);
        [loopCommands commit];
        return true;
    }

    // Runs the work command, then waits for it to report done. wfe: the core sleeps until a cache
    // line it reads changes, or for at most ~1us (the event stream).
    void runLoop()
    {
        setReturn(2);
        LoopControl* const mailbox = static_cast<LoopControl*>(control.contents);
        lastLaunch += 1;
        uint32_t const v = uint32_t(lastLaunch);
        mailbox->ticket.store(v, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        mailbox->go.store(v & 1, std::memory_order_release);
        auto const start = std::chrono::steady_clock::now();
        while (mailbox->done.load(std::memory_order_acquire) != v) {
#if defined(__aarch64__)
            __builtin_arm_wfe();
#endif
            MTLCommandBufferStatus const status = loopCommands.status;
            if (status == MTLCommandBufferStatusError or status == MTLCommandBufferStatusCompleted or secondsSince(start) > 10) {
                fprintf(stderr, "CumulativeMetal: the GPU loop stopped (%s)\n",
                        status == MTLCommandBufferStatusError ? loopCommands.error.localizedDescription.UTF8String : "launch not completed after 10s");
                abort();
            }
        }
    }

    // Ends the loop: stop, then go, so that the loop takes its Stream Return back to Metal's
    // stream and the command buffer completes.
    void stopLoop()
    {
        LoopControl* const mailbox = static_cast<LoopControl*>(control.contents);
        mailbox->stop.store(1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        mailbox->go.store(uint32_t(lastLaunch + 1) & 1, std::memory_order_release);
        auto const start = std::chrono::steady_clock::now();
        while (loopCommands.status != MTLCommandBufferStatusCompleted and loopCommands.status != MTLCommandBufferStatusError and secondsSince(start) < 1)
            std::this_thread::sleep_for(std::chrono::microseconds(50));
    }

    ~Device()
    {
        if (loopCommands != nil)
            stopLoop();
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
        // The GPU loop's commands use them: they must be resident in its command buffer, which is
        // running.
        id<MTLResidencySet> residency = Device::get().residency;
        if (residency != nil) {
            for (id<MTLBuffer> buffer : {params, activities, loads, newMin, newMax, fail})
                [residency addAllocation:buffer];
            [residency commit];
        }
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
    if (gpu.loopCommands != nil) {
        // The GPU loop: the work command on the constraint's buffers and nbPairs threads, then go.
        auto const start = std::chrono::steady_clock::now();
        id<MTLBuffer> const buffers[6] = {_buffers->params, _buffers->activities, _buffers->loads,
                                          _buffers->newMin, _buffers->newMax, _buffers->fail};
        for (int k = 0; k < 6; k += 1)
            [gpu.work setKernelBuffer:buffers[k] offset:0 atIndex:k];
        [gpu.work concurrentDispatchThreads:MTLSizeMake(nbPairs(_n, nbChanged), 1, 1)
                      threadsPerThreadgroup:MTLSizeMake(gpu.loopKernel.threadExecutionWidth, 1, 1)];
        gpu.runLoop();
        _stats.gpuLaunches += 1;
        _stats.gpuWait += secondsSince(start);
        return;
    }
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
