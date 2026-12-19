cmake_minimum_required(VERSION 3.28)

project(MiniCPP
        VERSION 1.1
        DESCRIPTION "CP Solver in C++"
        LANGUAGES CXX
)

# Build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
message(STATUS "BUILD_TYPE: ${CMAKE_BUILD_TYPE}")

# Options
option(BUILD_DOCS "Build the documentation (needs Doxygen)" ON)
option(BUILD_EXAMPLES "Build the examples" ON)
option(BUILD_PYTHON_BINDINGS "Build the Python bindings" ON)
option(BUILD_TESTING "Build the unit tests" ON)
option(ENABLE_GPU "Enable GPU support (Metal on macOS, CUDA elsewhere)" ${APPLE})
option(USE_CXX_EXCEPTIONS "Signal failures with C++ exceptions" OFF)
option(NATIVE_ARCH "Optimize for this machine's processor (-march=native); the binaries may not run elsewhere" ON)
message(STATUS "BUILD_DOCS: ${BUILD_DOCS}")
message(STATUS "BUILD_EXAMPLES: ${BUILD_EXAMPLES}")
message(STATUS "BUILD_PYTHON_BINDINGS: ${BUILD_PYTHON_BINDINGS}")
message(STATUS "BUILD_TESTING: ${BUILD_TESTING}")
message(STATUS "ENABLE_GPU: ${ENABLE_GPU}")
message(STATUS "USE_CXX_EXCEPTIONS: ${USE_CXX_EXCEPTIONS}")
message(STATUS "NATIVE_ARCH: ${NATIVE_ARCH}")

# C++
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
string(APPEND CMAKE_CXX_FLAGS " -Wall -Wsign-compare -Wno-unused-but-set-variable")
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    string(APPEND CMAKE_CXX_FLAGS " -Wno-vla-cxx-extension")   # VLAs are a GCC/Clang extension
endif()

# Processor-specific code, e.g. AVX-512 on x86: the cumulative constraint runs up to 4.8 times faster
if(NATIVE_ARCH)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag(-march=native HAS_MARCH_NATIVE)
    if(HAS_MARCH_NATIVE)
        string(APPEND CMAKE_CXX_FLAGS " -march=native")
    else()
        message(WARNING "NATIVE_ARCH: the compiler does not accept -march=native, building without it")
    endif()
endif()

# GPU backend: Metal on macOS, CUDA elsewhere
set(GPU_BACKEND "none")
if(ENABLE_GPU AND APPLE)
    set(GPU_BACKEND "Metal")
elseif(ENABLE_GPU)
    set(GPU_BACKEND "CUDA")
endif()
message(STATUS "GPU_BACKEND: ${GPU_BACKEND}")

# Metal
if(GPU_BACKEND STREQUAL "Metal")
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
endif()

# CUDA
if(GPU_BACKEND STREQUAL "CUDA")
    if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
        set(CMAKE_CUDA_ARCHITECTURES native)
    endif()
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    set(CMAKE_CUDA_STANDARD 20)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
    set(CMAKE_CUDA_SEPARABLE_COMPILATION ON)
    string(APPEND CMAKE_CUDA_FLAGS_DEBUG " -g -G")
    string(APPEND CMAKE_CUDA_FLAGS_RELWITHDEBINFO " -lineinfo")
    string(APPEND CMAKE_CUDA_FLAGS " -Xnvlink -w") # Suppress link warnings
    string(APPEND CMAKE_CUDA_FLAGS " --diag-suppress=68,128,177,550,815,830,997,2417")
    if(HAS_MARCH_NATIVE)
        string(APPEND CMAKE_CUDA_FLAGS " -Xcompiler=-march=native") # host code of the .cu files
    endif()
endif()

# Dependencies (open-source)
include(FetchContent)
FetchContent_Declare(
        json                                # JSON parsing
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG        v3.12.0
        GIT_SHALLOW    TRUE
)
FetchContent_Declare(
        cli11                               # Command-line parsing
        GIT_REPOSITORY https://github.com/CLIUtils/CLI11.git
        GIT_TAG        v2.7.2
        GIT_SHALLOW    TRUE
)
set(MINICPP_DEPENDENCIES json cli11)
if(BUILD_PYTHON_BINDINGS)
    find_package(Python 3 REQUIRED COMPONENTS Interpreter Development.Module)
    FetchContent_Declare(
            pybind11                        # Python bindings
            GIT_REPOSITORY https://github.com/pybind/pybind11.git
            GIT_TAG        v3.0.1           # or the latest 3.x tag
            GIT_SHALLOW    TRUE
    )
    list(APPEND MINICPP_DEPENDENCIES pybind11)
endif()
if(BUILD_DOCS)
    FetchContent_Declare(
            doxygen-awesome-css             # Documentation theme
            GIT_REPOSITORY https://github.com/jothepro/doxygen-awesome-css.git
            GIT_TAG        v2.5.0
            GIT_SHALLOW    TRUE
    )
    list(APPEND MINICPP_DEPENDENCIES doxygen-awesome-css)
endif()
FetchContent_MakeAvailable(${MINICPP_DEPENDENCIES})
if(BUILD_DOCS)
    # Known only once fetched: the theme's directory, for Doxyfile.in.
    FetchContent_GetProperties(doxygen-awesome-css SOURCE_DIR AWESOME_CSS_DIR)
endif()

# Targets
add_subdirectory(src)
if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()
if(BUILD_TESTING)
    enable_testing()                        # run with ctest from the build dir
    add_subdirectory(tests)
endif()
if(BUILD_PYTHON_BINDINGS)
    add_subdirectory(bindings/python)
endif()

# Documentation
if(BUILD_DOCS)
    find_package(Doxygen REQUIRED OPTIONAL_COMPONENTS dot)
    configure_file(docs/Doxyfile.in Doxyfile @ONLY)
    # Doxygen always regenerates everything, so run it only when one of its inputs
    # changed: the target depends on a stamp file that is older than any input.
    # The globs follow INPUT/FILE_PATTERNS in Doxyfile.in; CONFIGURE_DEPENDS notices
    # added or removed files.
    set(DOXYGEN_PATTERNS h hh hpp c cc cpp cxx cu cuh md)
    set(DOXYGEN_GLOBS)
    foreach(dir docs src examples)
        foreach(ext ${DOXYGEN_PATTERNS})
            list(APPEND DOXYGEN_GLOBS ${PROJECT_SOURCE_DIR}/${dir}/*.${ext})
        endforeach()
    endforeach()
    file(GLOB_RECURSE DOXYGEN_INPUTS CONFIGURE_DEPENDS ${DOXYGEN_GLOBS})
    set(DOXYGEN_STAMP ${PROJECT_BINARY_DIR}/docs/doxygen.stamp)
    add_custom_command(OUTPUT ${DOXYGEN_STAMP}
            COMMAND Doxygen::doxygen ${PROJECT_BINARY_DIR}/Doxyfile
            COMMAND ${CMAKE_COMMAND} -E touch ${DOXYGEN_STAMP}
            DEPENDS ${PROJECT_BINARY_DIR}/Doxyfile ${PROJECT_SOURCE_DIR}/README.md ${DOXYGEN_INPUTS}
            WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
            COMMENT "Generating the C++ documentation (Doxygen)"
            VERBATIM
    )
    add_custom_target(docs DEPENDS ${DOXYGEN_STAMP})
endif()
