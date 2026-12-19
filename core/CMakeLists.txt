cmake_minimum_required(VERSION 3.20)
project(ShardVault LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# MPI: MS-MPI via the MSYS2 package mingw-w64-ucrt-x86_64-msmpi
find_package(MPI REQUIRED COMPONENTS CXX)
# OpenMP: g++ -fopenmp
find_package(OpenMP REQUIRED COMPONENTS CXX)

add_executable(shardvault
  src/main.cpp
)

target_include_directories(shardvault PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_link_libraries(shardvault PRIVATE MPI::MPI_CXX OpenMP::OpenMP_CXX)

if(WIN32)
  target_link_libraries(shardvault PRIVATE ws2_32)  # Winsock, for the dashboard bridge (Phase 4)
endif()

target_compile_options(shardvault PRIVATE -Wall -Wextra)

# Put the exe directly in the build dir (build/shardvault.exe)
set_target_properties(shardvault PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
