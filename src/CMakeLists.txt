# Core library
add_library(copl
        core/acstr.cpp
        core/commandList.cpp
        core/constraint.cpp
        core/domain.cpp
        core/fail.cpp
        core/intvar.cpp
        core/solver.cpp
        core/store.cpp
        core/tracer.cpp
        core/trail.cpp
        core/trailable.cpp

        search/search.cpp

        constraints/alldifferent.cpp
        constraints/binpacking.cpp
        constraints/cardinality.cpp
        constraints/circuit.cpp
        constraints/clause.cpp
        constraints/cumulative.cpp
        constraints/disjunctive.cpp
        constraints/disjunctiveresource.cpp
        constraints/element.cpp
        constraints/lex.cpp
        constraints/lexchainbit.cpp
        constraints/matching.cpp
        constraints/maximum.cpp
        constraints/product.cpp
        constraints/knapsack.cpp
        constraints/cdisj.cpp
        constraints/profile.cpp
        constraints/regular.cpp
        constraints/sum.cpp
        constraints/table.cpp
        constraints/tasksequence.cpp
        constraints/ttable.cpp

        mdd/mdd.cpp
        mdd/mddAbs.cpp
        mdd/mddAlldiff.cpp
        mdd/mddAmong.cpp
        mdd/mddGcc.cpp
        mdd/mddGoc.cpp
        mdd/mddMaximumCutObjective.cpp
        mdd/mddPrecedence.cpp
        mdd/mddSeq.cpp
        mdd/mddSum.cpp
        mdd/mddTSPSum.cpp
        mdd/mdddelta.cpp
        mdd/mddnode.cpp
        mdd/mddrelax.cpp
        mdd/mddstate.cpp

        util/bitset.cpp
        util/mallocWatch.cpp
        util/RuntimeMonitor.cpp
)

# PUBLIC: everything linking copl includes headers as "core/solver.hpp" etc.
target_include_directories(copl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

if(USE_CXX_EXCEPTIONS)
    target_compile_definitions(copl PUBLIC CPPFAIL=1)
endif()

if(GPU_BACKEND STREQUAL "CUDA")
    target_sources(copl PRIVATE
            constraints/binpacking_gpu.cu
            constraints/cumulative_gpu.cu
            constraints/cumulative_gpu2.cu
            scheduling/scheduling_gpu.cu
    )
    target_compile_definitions(copl PUBLIC ENABLE_GPU=1)
    target_link_libraries(copl PUBLIC CUDA::cudart)
    # Device-link inside copl: consumers without CUDA sources (the Python module) never run that step
    set_target_properties(copl PROPERTIES CUDA_RESOLVE_DEVICE_SYMBOLS ON)
endif()

if(GPU_BACKEND STREQUAL "Metal")
    # The kernel becomes a C++ string that Metal compiles at run time: the offline
    # compiler (xcrun metal) comes only with the full Xcode.
    set(METAL_KERNEL ${CMAKE_CURRENT_SOURCE_DIR}/constraints/cumulative_metal.metal)
    set(METAL_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${METAL_KERNEL})
    file(READ ${METAL_KERNEL} METAL_KERNEL_SOURCE)
    file(CONFIGURE OUTPUT ${METAL_GENERATED_DIR}/cumulative_metal_source.hpp
            CONTENT "#pragma once

static char const CumulativeMetalSource[] = R\"MSL(@METAL_KERNEL_SOURCE@)MSL\";
" @ONLY)
    target_sources(copl PRIVATE constraints/cumulative_metal.mm)
    set_source_files_properties(constraints/cumulative_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_include_directories(copl PRIVATE ${METAL_GENERATED_DIR})
    target_compile_definitions(copl PUBLIC ENABLE_METAL=1)
    target_link_libraries(copl PUBLIC "-framework Metal" "-framework Foundation")
endif()
