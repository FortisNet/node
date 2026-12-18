NODE_OS ?= $(abspath ../../node-os)
BUILD ?= $(NODE_OS)/build
NATIVE = $(MAKE) -C "$(NODE_OS)" -f Makefile -f "$(CURDIR)/native/proof.mk" BUILD="$(BUILD)"
# These targets share the Node OS object directory across recursive makes.
.NOTPARALLEL:
.PHONY: all test fixture package
all:
	$(NATIVE) "$(BUILD)/fortis-register" "$(BUILD)/fortis-proof"
test:
	$(NATIVE) "$(BUILD)/registration-test"
	"$(BUILD)/registration-test"
fixture:
	@test -n "$(FIXTURE)" && test -d "$(FIXTURE)"
	$(NATIVE) "$(BUILD)/registration-test" "$(BUILD)/fortis-keyd" "$(BUILD)/fortis-proof"
	@set -eu; "$(BUILD)/fortis-keyd" "$(FIXTURE)/store" "$(FIXTURE)/run" >"$(FIXTURE)/keyd.log" 2>&1 & pid=$$!; \
	trap 'kill "$$pid" 2>/dev/null || :; wait "$$pid" 2>/dev/null || :' EXIT; \
	i=0; while ! test -S "$(FIXTURE)/run/node.sock"; do kill -0 "$$pid"; i=$$((i+1)); test "$$i" -lt 120; sleep 1; done; \
	"$(BUILD)/registration-test" "$(FIXTURE)"
package:
	@test -n "$(OUT)" && test "$$(uname -sm)" = "Linux x86_64"
	mkdir "$(OUT)"
	$(MAKE) all BUILD="$(abspath $(OUT))/build" PROOF_LDFLAGS="-static -s"
	cd "$(OUT)" && install -m755 build/fortis-register build/fortis-proof . && sha256sum fortis-register fortis-proof > SHA256SUMS && sha256sum SHA256SUMS
