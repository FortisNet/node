# Overlay on the Node OS makefile so both programs use keyd's exact algorithms.
PROOF_SOURCE := $(dir $(lastword $(MAKEFILE_LIST)))proof.cpp
$(BUILD)/fortis-proof: $(PROOF_SOURCE) $(dir $(PROOF_SOURCE))../registration.h $(call object,$(KEYS_CLIENT_SOURCES)) $(CRYPTO_LIBS) $(MBEDTLS_LIBS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(PROOF_SOURCE) $(filter %.o,$^) $(CRYPTO_LIBS) $(MBEDTLS)/library/libmbedcrypto.a -pthread $(PROOF_LDFLAGS) -o $@

REG_DIR := $(dir $(PROOF_SOURCE))..
REG_HEADERS := $(REG_DIR)/registration.h
REG_COMMON := $(REG_DIR)/record.cpp $(REG_DIR)/signing.cpp lib/bounded_json.cpp
REG_OBJECTS := $(call object,$(KEYS_CLIENT_SOURCES)) $(CRYPTO_LIBS) $(MBEDTLS_LIBS)
$(BUILD)/fortis-register: $(REG_DIR)/agent.cpp $(REG_DIR)/transport.cpp $(REG_DIR)/host.cpp lib/outbound_https.cpp $(REG_COMMON) $(REG_HEADERS) $(REG_OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(filter %.cpp,$^) $(REG_OBJECTS) -pthread $(PROOF_LDFLAGS) -o $@
$(BUILD)/registration-test: $(REG_DIR)/test.cpp $(REG_COMMON) $(REG_HEADERS) $(REG_OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(filter %.cpp,$^) $(REG_OBJECTS) -pthread -o $@
