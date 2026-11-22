#include "keygen.hpp"
#include "ticket_template.hpp"

#include <mbedtls/md5.h>
#include <mbedtls/sha1.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/aes.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

static const uint8_t WIIU_COMMON_KEY[16] = {
    0xD7, 0xB0, 0x04, 0x02, 0x65, 0x9B, 0xA2, 0xAB,
    0xD2, 0xCB, 0x0D, 0xB2, 0x7F, 0xA2, 0xB6, 0x56
};

static const char* KEYGEN_SECRET = "fd040105060b111c2d49";

static const char* getPassword(uint8_t keyType) {
    switch (keyType) {
        case 0: return "mypass";
        case 1: return "nintendo";
        case 2: return "test";
        case 3: return "1234567890";
        case 4: return "Lucy131211";
        case 5: return "fbf10";
        case 6: return "5678";
        case 7: return "1234";
        case 8: return "";
        case 9: return "MAGIC";
        default: return "mypass";
    }
}

bool KeyGen::generateKey(uint64_t titleId, uint8_t keyType, uint8_t outEncryptedKey[16]) {
    char tidBuf[17];
    snprintf(tidBuf, sizeof(tidBuf), "%016llx", (unsigned long long)titleId);
    std::string tid = tidBuf;

    std::string tmp = tid;
    while (tmp.length() >= 2 && tmp[0] == '0' && tmp[1] == '0') {
        tmp = tmp.substr(2);
    }

    std::string h = std::string(KEYGEN_SECRET) + tmp;
    size_t bhl = h.length() / 2;
    std::vector<uint8_t> bh(bhl);
    for (size_t j = 0; j < bhl; ++j) {
        size_t i = j * 2;
        bh[j] = (uint8_t)(((h[i] % 32 + 9) % 25) * 16 + ((h[i + 1] % 32 + 9) % 25));
    }

    uint8_t md5sum[16];
    mbedtls_md5_ret(bh.data(), bh.size(), md5sum);

    const char* pwd = getPassword(keyType);
    size_t pwdLen = strlen(pwd);

    mbedtls_md_context_t mdCtx;
    mbedtls_md_init(&mdCtx);
    const mbedtls_md_info_t* mdInfo = mbedtls_md_info_from_type(MBEDTLS_MD_SHA1);
    if (mbedtls_md_setup(&mdCtx, mdInfo, 1) != 0) {
        mbedtls_md_free(&mdCtx);
        return false;
    }

    uint8_t key[16];
    if (mbedtls_pkcs5_pbkdf2_hmac(&mdCtx, (const unsigned char*)pwd, pwdLen, md5sum, 16, 20, 16, key) != 0) {
        mbedtls_md_free(&mdCtx);
        return false;
    }
    mbedtls_md_free(&mdCtx);

    uint8_t iv[16];
    memset(iv, 0, sizeof(iv));
    for (size_t j = 0; j < 4; ++j) {
        size_t i = j * 2;
        iv[j] = (uint8_t)(((tid[i] % 32 + 9) % 25) * 16 + ((tid[i + 1] % 32 + 9) % 25));
    }

    // PKCS7 padding: 16 bytes padded to 32 bytes (16 bytes of 0x10)
    uint8_t paddedKey[32];
    memcpy(paddedKey, key, 16);
    memset(paddedKey + 16, 0x10, 16);

    uint8_t encrypted[32];
    uint8_t ivCopy[16];
    memcpy(ivCopy, iv, 16);

    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    mbedtls_aes_setkey_enc(&aes, WIIU_COMMON_KEY, 128);
    mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, 32, ivCopy, paddedKey, encrypted);
    mbedtls_aes_free(&aes);

    memcpy(outEncryptedKey, encrypted, 16);
    return true;
}

bool KeyGen::generateTicket(const std::string& outputPath, uint64_t titleId, const uint8_t encryptedKey[16], uint16_t titleVersion) {
    if (TICKET_TEMPLATE_SIZE < 848) {
        return false;
    }

    std::vector<uint8_t> ticket(TICKET_TEMPLATE, TICKET_TEMPLATE + TICKET_TEMPLATE_SIZE);

    // Offset 0x1BF: encrypted key (16 bytes)
    memcpy(&ticket[0x1BF], encryptedKey, 16);

    // Offset 476 (0x1DC): title ID (8 bytes Big Endian)
    for (int i = 0; i < 8; ++i) {
        ticket[476 + i] = (uint8_t)((titleId >> ((7 - i) * 8)) & 0xFF);
    }

    // Offset 486 (0x1E6): title version (2 bytes Big Endian)
    ticket[486] = (uint8_t)((titleVersion >> 8) & 0xFF);
    ticket[487] = (uint8_t)(titleVersion & 0xFF);

    std::ofstream out(outputPath, std::ios::binary);
    if (!out.is_open()) return false;

    out.write((const char*)ticket.data(), ticket.size());
    out.close();
    return true;
}

bool KeyGen::generateCert(const std::string& outputPath, const uint8_t* cert1, size_t cert1Len, const uint8_t* cert2, size_t cert2Len) {
    std::ofstream out(outputPath, std::ios::binary);
    if (!out.is_open()) return false;

    if (cert1 && cert1Len > 0) {
        out.write((const char*)cert1, cert1Len);
    }
    if (cert2 && cert2Len > 0) {
        out.write((const char*)cert2, cert2Len);
    }
    if (ROOT_CERT_SIZE > 0) {
        out.write((const char*)ROOT_CERT, ROOT_CERT_SIZE);
    }

    out.close();
    return true;
}
