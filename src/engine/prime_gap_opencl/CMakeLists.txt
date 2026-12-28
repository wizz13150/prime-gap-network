cmake_minimum_required(VERSION 3.22)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(PrimeGapOpenCL LANGUAGES CXX)
endif()

set(kernels "${CMAKE_CURRENT_SOURCE_DIR}/kernels.cl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${kernels}")
file(READ "${kernels}" kernel_source)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/opencl_kernel_source.h" CONTENT
    "#pragma once\ninline constexpr char openclKernelSource[] = R\"pgn_opencl(${kernel_source})pgn_opencl\";\n")

add_executable(prime-gap-worker-opencl worker.cpp opencl_runtime.cpp)
target_compile_features(prime-gap-worker-opencl PRIVATE cxx_std_17)
target_include_directories(prime-gap-worker-opencl PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(prime-gap-worker-opencl PRIVATE ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(prime-gap-worker-opencl PRIVATE shell32)
endif()
