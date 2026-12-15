CXX ?= g++
CXXFLAGS ?= -O3 -std=c++20 -Wall -Wextra -Wpedantic -Werror -pthread
CPPFLAGS += -Iinclude -Ibench -Itests
OUT ?= build
HEADERS = $(wildcard fortiswire/include/fortiswire/*.hpp include/*.hpp bench/*.hpp tests/*.hpp)
TESTS = segmented unit receiver renew worker transport mobile stream stress
ifeq ($(shell uname -s),Linux)
TESTS += roaming
endif
BENCHES = baseline batch crypto tunnel privacy memory scale churn dispatch queues segments
.PHONY: all check fuzz benchmarks
all: $(addprefix $(OUT)/,$(TESTS))
benchmarks: $(addprefix $(OUT)/,$(BENCHES))
$(OUT):
	mkdir -p $@
$(OUT)/unit $(OUT)/control $(OUT)/baseline $(OUT)/batch: LDLIBS =
$(OUT)/crypto: LDLIBS = -lcrypto
LDLIBS = -lssl -lcrypto
$(OUT)/%: tests/%.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
$(OUT)/%: bench/%.cpp $(HEADERS) | $(OUT)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
check: all
	@set -eu; root="$(CURDIR)"; keys=$$(mktemp -d); trap 'rm -rf "$$keys"' EXIT; \
	  cd "$$keys"; sh "$$root/tests/credentials.sh"; \
	  for test in $(TESTS); do "$(abspath $(OUT))/$$test"; done

FUZZ_CXX ?= clang++-18
fuzz: | $(OUT)
	mkdir -p $(OUT)/corpus
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -DSEED tests/fuzz.cpp -o $(OUT)/seed
	$(OUT)/seed > $(OUT)/corpus/aggregate
	$(FUZZ_CXX) $(CPPFLAGS) -std=c++20 -O1 -g -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all tests/fuzz.cpp -o $(OUT)/fuzz
	$(OUT)/fuzz -runs=100000 -seed=441 -max_len=2048 -artifact_prefix=$(OUT)/ $(OUT)/corpus

.PHONY: fortiswire
fortiswire: $(OUT)/fortiswire
# The fixed-route binary does not implement the pool control extension.
$(OUT)/fortiswire: override CPPFLAGS += -DFORTISWIRE_FIXED_PROFILES
$(OUT)/fortiswire: src/fortiswire.cpp $(wildcard fortiswire/include/fortiswire/*.hpp include/*.hpp) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@

.PHONY: fortis-link
fortis-link: $(OUT)/fortis-link
$(OUT)/fortis-link: src/link.cpp $(HEADERS) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@

.PHONY: fortiswired
fortiswired: $(OUT)/fortiswired
$(OUT)/fortiswired: src/fortiswired.cpp $(HEADERS) | $(OUT)
	$(CXX) -Iinclude $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
