#pragma once

#include <Arduino.h>

class NetworkClientSecure;

namespace net {

/**
 * Makes mbedTLS allocate from PSRAM (falling back to internal RAM). The precompiled framework
 * uses CONFIG_MBEDTLS_INTERNAL_MEM_ALLOC, so each HTTPS request otherwise needs ~30-40 KB of
 * internal RAM, including a ~16 KB contiguous input buffer. With the LVGL UI, Wi-Fi and lwIP
 * also in internal RAM, that failed within minutes of boot ("SSL - Memory allocation failed",
 * reported by HTTPClient as "connection refused"). Call once in setup(), before any TLS.
 */
void useExternalTlsMemory();

/**
 * Error text for a failed HTTPClient request. For connect failures (which HTTPClient always
 * calls "connection refused") this appends the TLS layer's own error, e.g. a memory or
 * certificate problem, so the on-screen message points at the real cause.
 */
String httpErrorText(int code, NetworkClientSecure &client);

}  // namespace net
