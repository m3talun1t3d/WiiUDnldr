#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct TmdContent {
    uint32_t id = 0;
    uint16_t index = 0;
    uint16_t type = 0;
    uint64_t size = 0;
    std::vector<uint8_t> hash;

    bool isHashed() const {
        return (type & 0x0002) != 0;
    }
};

class TmdParser {
public:
    uint64_t titleId = 0;
    uint8_t version = 0;
    uint16_t titleVersion = 0;
    uint16_t contentCount = 0;
    std::vector<TmdContent> contents;

    std::vector<uint8_t> cert1;
    std::vector<uint8_t> cert2;

    bool parse(const std::vector<uint8_t>& data);
    bool parseFile(const std::string& filePath);

    uint64_t calculateTotalSize() const;
};
