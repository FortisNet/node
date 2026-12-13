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
