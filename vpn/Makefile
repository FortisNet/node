CXX ?= g++
CXXFLAGS ?= -O3 -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread
CPPFLAGS += -Iinclude -Ibench
OUT ?= build
HEADERS = $(wildcard include/*.hpp bench/*.hpp)
$(OUT):
	mkdir -p $@
$(OUT)/baseline: bench/baseline.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@
$(OUT)/batch: bench/batch.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@
$(OUT)/crypto: bench/crypto.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lcrypto -o $@
CPPFLAGS += -Itests
$(OUT)/unit: tests/unit.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@
$(OUT)/transport: tests/transport.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
$(OUT)/tunnel: bench/tunnel.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
$(OUT)/privacy: bench/privacy.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
.PHONY: fuzz
FUZZ_CXX ?= clang++-18
fuzz: | $(OUT)
	mkdir -p $(OUT)/corpus
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -DSEED tests/fuzz.cpp -o $(OUT)/seed
	$(OUT)/seed > $(OUT)/corpus/aggregate
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all tests/fuzz.cpp -o $(OUT)/fuzz
	$(OUT)/fuzz -runs=100000 -seed=441 -max_len=2048 -artifact_prefix=$(OUT)/ $(OUT)/corpus
$(OUT)/worker: tests/worker.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
$(OUT)/memory: bench/memory.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
$(OUT)/tun: bench/tun.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
$(OUT)/stress: tests/stress.cpp tests/fixture.hpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -lssl -lcrypto -o $@
