cmake_minimum_required(VERSION 3.16)
project(truck CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(LLVM REQUIRED CONFIG)          # LLVM 17 or newer
message(STATUS "Using LLVM ${LLVM_PACKAGE_VERSION}")
include_directories(${LLVM_INCLUDE_DIRS})
separate_arguments(LLVM_DEFS NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFS})

add_executable(truck truck.cpp)
target_compile_options(truck PRIVATE -fexceptions -frtti)  # truck uses exceptions for diagnostics
llvm_map_components_to_libnames(LLVM_LIBS support core passes target native)
target_link_libraries(truck PRIVATE ${LLVM_LIBS})
