#include "tls.h"

#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <esp_heap_caps.h>
#include <mbedtls/platform.h>

namespace net {
namespace {

void *tlsCalloc(size_t n, size_t size) {
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                   MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// heap_caps_free() handles both heaps, including blocks allocated before the switch.
void tlsFree(void *p) { heap_caps_free(p); }

}  // namespace

void useExternalTlsMemory() {
    if (ESP.getPsramSize() == 0) return;  // keep the default (internal) allocator
    mbedtls_platform_set_calloc_free(tlsCalloc, tlsFree);
}

String httpErrorText(int code, NetworkClientSecure &client) {
    if (code >= 0) return String("HTTP ") + code;
    String text = String("HTTP: ") + HTTPClient::errorToString(code);
    if (code == HTTPC_ERROR_CONNECTION_REFUSED) {
        char buf[96] = "";
        if (client.lastError(buf, sizeof buf) != 0 && buf[0] != '\0') text = String("TLS: ") + buf;
    }
    return text;
}

}  // namespace net
