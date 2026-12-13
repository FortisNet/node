# VPN risks

- No experimental deployment, customer traffic, live routing, NIC, reboot, firewall or kernel changes without explicit approval. Require independent security review before use.
- ThreadSanitizer reported concurrent ASN1_STRING_cmp / ASN1_STRING_set during concurrent handshakes with a shared credential context (8f28bb1). System libcrypto is uninstrumented. Moved contexts inside each worker to avoid shared certificate state. Three unsuppressed TSan runs of 128 handshakes and 131,072 records passed after isolation. Independent review remains required.
