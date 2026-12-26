cmake_minimum_required(VERSION 3.20)
project(FlowsInGraphs)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(MPI REQUIRED)
find_package(OpenMP REQUIRED)

include_directories(${PROJECT_SOURCE_DIR}/include)

file(GLOB SOURCES "src/*.cpp")
add_library(graph_generator STATIC ${SOURCES})
target_include_directories(graph_generator PUBLIC ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(graph_generator PUBLIC
    MPI::MPI_CXX
    OpenMP::OpenMP_CXX)
add_executable(graph-example examples/main.cpp)
target_link_libraries(graph-example PRIVATE 
    graph_generator
    MPI::MPI_CXX
    OpenMP::OpenMP_CXX)

add_executable(bench_omp tests/bench_omp.cpp)
set_target_properties(bench_omp PROPERTIES OUTPUT_NAME bench-omp)
target_link_libraries(bench_omp PRIVATE graph_generator)

add_executable(bench_mpi tests/bench_mpi.cpp)
set_target_properties(bench_mpi PROPERTIES OUTPUT_NAME bench-mpi)
target_link_libraries(bench_mpi PRIVATE graph_generator)
