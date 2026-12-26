CXX ?= g++
CXXFLAGS_BASE := -std=c++20 -Wall -Wextra -Wpedantic -pthread -Iinclude
CXXFLAGS_OPT := $(CXXFLAGS_BASE) -O2
CXXFLAGS_ASAN := $(CXXFLAGS_BASE) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CXXFLAGS_TSAN := $(CXXFLAGS_BASE) -O1 -g -fsanitize=thread -fno-omit-frame-pointer

BUILD_DIR ?= build
ASAN_DIR ?= build-asan
TSAN_DIR ?= build-tsan

CORE_SRCS := \
	src/common/crc32.cpp \
	src/common/metrics.cpp \
	src/storage/wal_manager.cpp \
	src/storage/memtable.cpp \
	src/storage/buffer_pool.cpp \
	src/storage/sstable.cpp \
	src/storage/compaction.cpp \
	src/storage/index_manager.cpp \
	src/storage/storage_engine.cpp \
	src/concurrency/thread_pool.cpp \
	src/database/database.cpp \
	src/network/protocol.cpp \
	src/network/connection_manager.cpp \
	src/network/request_handler.cpp \
	src/network/request_router.cpp \
	src/network/tcp_server.cpp \
	src/network/tcp_client.cpp \
	src/distributed/node.cpp \
	src/distributed/node_manager.cpp \
	src/distributed/recovery_manager.cpp \
	src/distributed/replication_manager.cpp \
	src/distributed/cluster_router.cpp

CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/obj/%.o,$(CORE_SRCS))
ASAN_OBJS := $(patsubst src/%.cpp,$(ASAN_DIR)/obj/%.o,$(CORE_SRCS))
TSAN_OBJS := $(patsubst src/%.cpp,$(TSAN_DIR)/obj/%.o,$(CORE_SRCS))

APPS := atlas_node atlas_router atlas_cli atlas_bench
TESTS := test_data_structures test_storage_engine test_crash_recovery test_concurrency test_networking test_distributed

.PHONY: all apps tests test test-asan test-tsan bench clean

all: apps tests

apps: $(addprefix $(BUILD_DIR)/,$(APPS))
tests: $(addprefix $(BUILD_DIR)/,$(TESTS))

$(BUILD_DIR)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_OPT) -c $< -o $@

$(BUILD_DIR)/libatlas_core.a: $(CORE_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(BUILD_DIR)/atlas_%: src/apps/atlas_%.cpp $(BUILD_DIR)/libatlas_core.a
	$(CXX) $(CXXFLAGS_OPT) $< $(BUILD_DIR)/libatlas_core.a -o $@

$(BUILD_DIR)/test_%: tests/test_%.cpp $(BUILD_DIR)/libatlas_core.a
	$(CXX) $(CXXFLAGS_OPT) $< $(BUILD_DIR)/libatlas_core.a -o $@

test: tests
	@set -e; for t in $(TESTS); do echo "=== Running $$t ==="; $(BUILD_DIR)/$$t; done

bench: $(BUILD_DIR)/atlas_bench
	$(BUILD_DIR)/atlas_bench

# AddressSanitizer + UndefinedBehaviorSanitizer build & run
$(ASAN_DIR)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_ASAN) -c $< -o $@

$(ASAN_DIR)/libatlas_core.a: $(ASAN_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(ASAN_DIR)/test_%: tests/test_%.cpp $(ASAN_DIR)/libatlas_core.a
	$(CXX) $(CXXFLAGS_ASAN) $< $(ASAN_DIR)/libatlas_core.a -o $@

test-asan: $(addprefix $(ASAN_DIR)/,test_data_structures test_storage_engine test_concurrency test_networking test_distributed)
	@set -e; for t in test_data_structures test_storage_engine test_concurrency test_networking test_distributed; do echo "=== ASan+UBSan: $$t ==="; $(ASAN_DIR)/$$t; done

# ThreadSanitizer build & run (uses setarch -R for Linux 6.6+ ASLR compatibility)
$(TSAN_DIR)/obj/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS_TSAN) -c $< -o $@

$(TSAN_DIR)/libatlas_core.a: $(TSAN_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

$(TSAN_DIR)/test_%: tests/test_%.cpp $(TSAN_DIR)/libatlas_core.a
	$(CXX) $(CXXFLAGS_TSAN) $< $(TSAN_DIR)/libatlas_core.a -o $@

test-tsan: $(TSAN_DIR)/test_concurrency $(TSAN_DIR)/test_networking
	@set -e; for t in test_concurrency test_networking; do echo "=== TSan: $$t ==="; setarch $$(uname -m) -R $(TSAN_DIR)/$$t; done

clean:
	rm -rf $(BUILD_DIR) $(ASAN_DIR) $(TSAN_DIR)
