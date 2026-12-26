cmake_minimum_required(VERSION 3.20)
project(AtlasStore VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(ATLAS_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(ATLAS_ENABLE_TSAN "Enable ThreadSanitizer" OFF)
option(ATLAS_BUILD_TESTS "Build unit and integration test suites" ON)

find_package(Threads REQUIRED)

set(ATLAS_CORE_SOURCES
    src/common/crc32.cpp
    src/common/metrics.cpp
    src/storage/wal_manager.cpp
    src/storage/memtable.cpp
    src/storage/buffer_pool.cpp
    src/storage/sstable.cpp
    src/storage/compaction.cpp
    src/storage/index_manager.cpp
    src/storage/storage_engine.cpp
    src/concurrency/thread_pool.cpp
    src/database/database.cpp
    src/network/protocol.cpp
    src/network/connection_manager.cpp
    src/network/request_handler.cpp
    src/network/request_router.cpp
    src/network/tcp_server.cpp
    src/network/tcp_client.cpp
    src/distributed/node.cpp
    src/distributed/node_manager.cpp
    src/distributed/recovery_manager.cpp
    src/distributed/replication_manager.cpp
    src/distributed/cluster_router.cpp
)

add_library(atlas_core STATIC ${ATLAS_CORE_SOURCES})
target_include_directories(atlas_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(atlas_core PUBLIC Threads::Threads)
target_compile_options(atlas_core PUBLIC -Wall -Wextra -Wpedantic)

if(ATLAS_ENABLE_ASAN AND ATLAS_ENABLE_TSAN)
    message(FATAL_ERROR "ATLAS_ENABLE_ASAN and ATLAS_ENABLE_TSAN cannot be enabled simultaneously")
endif()

if(ATLAS_ENABLE_ASAN)
    target_compile_options(atlas_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer -g)
    target_link_options(atlas_core PUBLIC -fsanitize=address,undefined)
elseif(ATLAS_ENABLE_TSAN)
    target_compile_options(atlas_core PUBLIC -fsanitize=thread -fno-omit-frame-pointer -g)
    target_link_options(atlas_core PUBLIC -fsanitize=thread)
endif()

add_executable(atlas_node src/apps/atlas_node.cpp)
target_link_libraries(atlas_node PRIVATE atlas_core)

add_executable(atlas_router src/apps/atlas_router.cpp)
target_link_libraries(atlas_router PRIVATE atlas_core)

add_executable(atlas_cli src/apps/atlas_cli.cpp)
target_link_libraries(atlas_cli PRIVATE atlas_core)

add_executable(atlas_bench src/apps/atlas_bench.cpp)
target_link_libraries(atlas_bench PRIVATE atlas_core)

if(ATLAS_BUILD_TESTS)
    enable_testing()
    foreach(test_name
        test_data_structures
        test_storage_engine
        test_crash_recovery
        test_concurrency
        test_networking
        test_distributed)
        add_executable(${test_name} tests/${test_name}.cpp)
        target_link_libraries(${test_name} PRIVATE atlas_core)
        add_test(NAME ${test_name} COMMAND ${test_name})
    endforeach()
endif()
