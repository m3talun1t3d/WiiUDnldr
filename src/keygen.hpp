#pragma once

#include <string>
#include <vector>
#include <cstdint>

class KeyGen {
public:
    static bool generateKey(uint64_t titleId, uint8_t keyType, uint8_t outEncryptedKey[16]);
    static bool generateTicket(const std::string& outputPath, uint64_t titleId, const uint8_t encryptedKey[16], uint16_t titleVersion);
    static bool generateCert(const std::string& outputPath, const uint8_t* cert1, size_t cert1Len, const uint8_t* cert2, size_t cert2Len);
};
