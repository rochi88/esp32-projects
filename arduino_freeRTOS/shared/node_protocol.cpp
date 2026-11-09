// Master copy in arduino_freeRTOS/shared/: edit it there, then run shared/sync.sh.
#include "node_protocol.h"

#include <esp_mac.h>
#include <mbedtls/md.h>

static void computeTag(const void *message, size_t len, const char *key, uint8_t out[NODE_TAG_LEN])
{
    uint8_t digest[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const unsigned char *)key, strlen(key),
                    (const unsigned char *)message, len - NODE_TAG_LEN, digest);
    memcpy(out, digest, NODE_TAG_LEN);
}

void nodeSign(void *message, size_t len, const char *key)
{
    computeTag(message, len, key, (uint8_t *)message + len - NODE_TAG_LEN);
}

bool nodeVerify(const void *message, size_t len, const char *key)
{
    if (len < sizeof(NodeHeader) + NODE_TAG_LEN) {
        return false;
    }
    const NodeHeader *header = (const NodeHeader *)message;
    if (header->magic != NODE_MAGIC || header->version != NODE_VERSION) {
        return false;
    }

    uint8_t expected[NODE_TAG_LEN];
    computeTag(message, len, key, expected);
    const uint8_t *tag = (const uint8_t *)message + len - NODE_TAG_LEN;
    uint8_t diff = 0;
    for (size_t i = 0; i < NODE_TAG_LEN; i++) { // constant time
        diff |= expected[i] ^ tag[i];
    }
    return diff == 0;
}

void nodeFillHeader(NodeHeader &header, NodeMsgType type, NodeDeviceType deviceType)
{
    memset(&header, 0, sizeof(header));
    header.magic = NODE_MAGIC;
    header.version = NODE_VERSION;
    header.type = type;
    header.deviceType = deviceType;
    nodeLocalId(header.id);
}

void nodeLocalId(uint8_t id[NODE_ID_LEN])
{
    esp_efuse_mac_get_default(id);
}

String nodeIdToString(const uint8_t id[NODE_ID_LEN])
{
    char text[NODE_ID_LEN * 2 + 1];
    for (size_t i = 0; i < NODE_ID_LEN; i++) {
        snprintf(text + i * 2, 3, "%02x", id[i]);
    }
    return String(text);
}

bool nodeIdFromString(const char *text, uint8_t id[NODE_ID_LEN])
{
    if (text == nullptr) {
        return false;
    }
    size_t digits = 0;
    uint8_t value[NODE_ID_LEN] = {};
    for (const char *p = text; *p; p++) {
        if (*p == ':' || *p == '-') {
            continue;
        }
        if (!isxdigit((unsigned char)*p) || digits >= NODE_ID_LEN * 2) {
            return false;
        }
        uint8_t nibble = isdigit((unsigned char)*p) ? *p - '0' : (tolower((unsigned char)*p) - 'a' + 10);
        value[digits / 2] = (value[digits / 2] << 4) | nibble;
        digits++;
    }
    if (digits != NODE_ID_LEN * 2) {
        return false;
    }
    memcpy(id, value, NODE_ID_LEN);
    return true;
}
