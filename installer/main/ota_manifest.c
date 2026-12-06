#include "self_update.h"
#include "cJSON.h"
#include <string.h>

static const cJSON *field(const cJSON *obj, const char *key) {
    return cJSON_GetObjectItemCaseSensitive(obj, key);
}
static bool equals(const cJSON *obj, const char *key, const char *text) {
    const char *s = cJSON_GetStringValue(field(obj, key));
    return s && !strcmp(s, text);
}
static int nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}
static bool printable(const char *text, size_t limit) {
    for (size_t i = 0; i <= limit; ++i) {
        unsigned char c = (unsigned char)text[i];
        if (!c) return i > 0;
        if (c < 0x21 || c > 0x7e) return false;
    }
    return false;
}
static bool parse_sha256(const char *hex, uint8_t sha256[32]) {
    if (!hex || strlen(hex) != 64) return false;
    for (unsigned i = 0; i < 32; ++i) {
        int hi = nibble(hex[2 * i]), lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        sha256[i] = (uint8_t)(hi * 16 + lo);
    }
    return true;
}

// Contract of GET {OTA_API_BASE}{OTA_API_UPDATE_PATH}:
// {"update_available":true,"version":"...","url":"http://103.116.246.203:8443/...",
//  "sha256":"<64 hex>","size":<bytes>,"notes":"..."}.
// A "no update" answer is a valid response but offers nothing to install.
static bool server_manifest(const cJSON *root, ota_offer_t *offer) {
    if (!cJSON_IsTrue(field(root, "update_available"))) return false;
    const char *version = cJSON_GetStringValue(field(root, "version"));
    const char *url = cJSON_GetStringValue(field(root, "url"));
    const char *hex = cJSON_GetStringValue(field(root, "sha256"));
    const cJSON *size = field(root, "size");
    bool ok = ota_version_text_valid(version) && url && printable(url, sizeof offer->url - 1) &&
        !strncmp(url, OTA_API_URL_PREFIX, strlen(OTA_API_URL_PREFIX)) && cJSON_IsNumber(size) &&
        size->valuedouble == size->valueint && size->valueint > (int)OTA_APP_OFFSET &&
        size->valueint <= (int)OTA_MAX_BYTES && parse_sha256(hex, offer->sha256);
    if (ok) {
        offer->size = (uint32_t)size->valueint;
        strcpy(offer->version, version);
        strcpy(offer->url, url);
    }
    return ok;
}

// Compatibility for journals without an owner token: the official community
// interface still answers with the play-72 catalog envelope.
static bool official_manifest(const cJSON *root, ota_offer_t *offer) {
    const cJSON *p = field(root, "play"), *fw = field(p, "firmware");
    const char *hex = cJSON_GetStringValue(field(fw, "sha256"));
    const cJSON *size = field(fw, "size");
    bool ok = cJSON_IsTrue(field(root, "ok")) && cJSON_GetNumberValue(field(p, "projectId")) == 72 &&
        equals(p, "slug", "xiaozhi-ai-chatbot") && equals(p, "status", "published") &&
        cJSON_IsTrue(field(fw, "available")) && equals(fw, "format", "esp-merged-0x0") &&
        equals(fw, "url", OTA_DOWNLOAD_PATH) && cJSON_IsNumber(size) &&
        size->valuedouble == size->valueint && size->valueint > (int)OTA_APP_OFFSET &&
        size->valueint <= (int)OTA_MAX_BYTES && parse_sha256(hex, offer->sha256);
    if (ok) {
        offer->size = (uint32_t)size->valueint;
        strcpy(offer->url, OTA_SITE OTA_DOWNLOAD_PATH);
        // The legacy envelope carries no version; derive it from the binary
        // header after download and only then compare against the request.
        offer->version[0] = 0;
    }
    return ok;
}

bool ota_manifest(const char *json, ota_offer_t *offer) {
    cJSON *root = cJSON_ParseWithOpts(json, NULL, true);
    if (!root) return false;
    bool ok = server_manifest(root, offer) || official_manifest(root, offer);
    cJSON_Delete(root);
    return ok;
}
