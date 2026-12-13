#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Official FoloToy community interface, kept as the compatibility fallback for
// journals written by an older firmware that did not store an owner token.
#if PASSPORT_XIAOZHI_EN
#define OTA_PROJECT_PATH "/api/plays/xiaozhi-ai-chatbot"
#define OTA_DOWNLOAD_PATH "/api/download/official/xiaozhi-ai-chatbot"
#define OTA_HOST "ai-passport.folotoy.com"
#else
#define OTA_PROJECT_PATH "/api/plays/id/72"
#define OTA_DOWNLOAD_PATH "/api/download/official/xiaozhi-ai-chatbot"
#define OTA_HOST "ai-passport.folotoy.cn"
#endif
#define OTA_SITE "https://" OTA_HOST

// Owner update service. The device and the resident installer both use this
// plain-HTTP origin; only the compatibility fallback above needs TLS.
#define OTA_API_BASE "http://103.116.246.203:8443"
#define OTA_API_UPDATE_PATH "/vocab/api/update"
#define OTA_API_URL_PREFIX "http://103.116.246.203:8443/"

#define OTA_APP_OFFSET 0x10000u
#define OTA_TABLE_OFFSET 0x8000u
#define OTA_TABLE_BYTES 0xc00u
#define OTA_JOURNAL 0x6b8000u
#define OTA_BACKUP  0x6b9000u
#define OTA_MAX_BYTES 6000000u
#define OTA_VERSION_BYTES 32
// One NUL-terminated owner token ([A-Za-z0-9_-], at most 64 characters).
#define OTA_TOKEN_BYTES 65
#define OTA_HEADER_BYTES 112
#define OTA_INSTALL_MARKER 0x49505234u

// Printable, NUL-terminated version text that fits the ESP application
// descriptor field. Deliberately not a semantic comparison: the update service
// owns version ordering, while the device only stores and compares strings.
bool ota_version_text_valid(const char *version);
// Empty, or a URL-safe owner token of 8..64 characters.
bool ota_token_text_valid(const char *token);
bool ota_version_compare(const char *left, const char *right, int *order);
bool ota_header_version(const uint8_t header[OTA_HEADER_BYTES], char version[OTA_VERSION_BYTES]);
