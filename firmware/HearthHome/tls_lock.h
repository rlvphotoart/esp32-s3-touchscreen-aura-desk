#pragma once
// Outbound HTTPS clients take this lock so two TLS sessions never compete for
// internal RAM (the pinned SDK allocates mbedTLS buffers internally).
void tls_client_lock();
void tls_client_unlock();
