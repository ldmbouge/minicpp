// The CUDA cumulative propagators behind Factory::cumulativeER (scheduling.hpp).
// Their headers need nvcc, so they are built here, inside copl, for every caller.
#include "scheduling/scheduling.hpp"
#include "constraints/cumulative_gpu.cuh"
#include "constraints/cumulative_gpu2.cuh"

namespace Factory {
   Constraint::Ptr cumulativeERCuda(Factory::Veci &s,
                                    std::vector<int> const &p,
                                    std::vector<int> const &h, int c,
                                    bool singleKernel)
   {
      if (singleKernel)
         return new CumulativeGPU2(s,p,h,c);
      return new CumulativeGPU(s,p,h,c);
   }
}
