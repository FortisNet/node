# Optional companion build. Keep normal object names, archives and generated
# documentation intact so both variants can be built in the same checkout.
FW_DIR := build/without-wireguard
FW_VARIANTS := server operations_routes release_routes api_docs_generated
FW_OBJECTS := $(filter-out $(addprefix build/,$(addsuffix .o,$(FW_VARIANTS))),$(OBJECTS)) \
              $(addprefix $(FW_DIR)/,$(addsuffix .o,$(FW_VARIANTS)))
.PHONY: node-without-wireguard
node-without-wireguard: $(FW_DIR)/fortis_node

$(FW_DIR)/fortis_node: $(FW_OBJECTS) $(INBOUND_TLS_LIBS)
	$(CXX) $(CXXFLAGS) $(HOST_PTHREAD_FLAGS) $(FW_OBJECTS) $(INBOUND_TLS_LIBS) -o $@

$(FW_DIR)/api_docs_generated.cpp: scripts/generate_api_docs.py scripts/api_docs_yaml.py scripts/route_bindings.py contracts/openapi.base.yaml contracts/api_v1_routes.def openapi.native.yaml src/operations/api_docs_generated.cpp vpn/node.mk
	@mkdir -p $(@D)
	PYTHONPATH=scripts python3 -B -c 'from generate_api_docs import generate; print(generate(wireguard=False)[0], end="")' > $@.tmp
	mv $@.tmp $@

$(FW_DIR)/api_docs_generated.o: $(FW_DIR)/api_docs_generated.cpp $(FLAGS_STAMP) vpn/node.mk | $(COMPILE_ORDER)
	$(CXX) $(CPPFLAGS) -Isrc $(CXXFLAGS) -Wno-overlength-strings -c $< -o $@

$(FW_DIR)/%.o: %.cpp $(FLAGS_STAMP) vpn/node.mk | $(COMPILE_ORDER)
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) -Isrc $(CXXFLAGS) -DFORTIS_WITHOUT_WIREGUARD -c $< -o $@

-include $(wildcard $(FW_DIR)/*.d)

.PHONY: test-node-without-wireguard
test-node-without-wireguard: node-without-wireguard build/fortis_node
	python3 -B vpn/tests/node_profile.py
