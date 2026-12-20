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
  src/coordinator.cpp
  src/bridge.cpp
  src/storage_node.cpp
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

# ---- Experiment E2 benchmark: OpenMP hashing alone, no MPI (Phase 5)
add_executable(sv_bench tools/sv_bench.cpp)
target_include_directories(sv_bench PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(sv_bench PRIVATE OpenMP::OpenMP_CXX)
target_compile_options(sv_bench PRIVATE -Wall -Wextra)
set_target_properties(sv_bench PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

# ---- Unit tests (no MPI needed): ctest --test-dir build --output-on-failure
enable_testing()
foreach(t test_sha256 test_chunk_store test_health_tracker test_repair_planner test_schedule)
  add_executable(${t} tests/${t}.cpp)
  target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
                                          ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
  target_link_libraries(${t} PRIVATE OpenMP::OpenMP_CXX)
  target_compile_options(${t} PRIVATE -Wall -Wextra)
  set_target_properties(${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
  add_test(NAME ${t} COMMAND ${t})
endforeach()

# Bridge test: loopback sockets, needs Winsock but no MPI.
add_executable(test_bridge tests/test_bridge.cpp src/bridge.cpp)
target_include_directories(test_bridge PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include
                                               ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
target_compile_options(test_bridge PRIVATE -Wall -Wextra)
if(WIN32)
  target_link_libraries(test_bridge PRIVATE ws2_32)
endif()
set_target_properties(test_bridge PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME test_bridge COMMAND test_bridge)
