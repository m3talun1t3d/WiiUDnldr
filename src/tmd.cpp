#include "tmd.hpp"
#include <fstream>
#include <cstring>

static uint16_t readU16BE(const uint8_t* ptr) {
    return (uint16_t)((ptr[0] << 8) | ptr[1]);
}

static uint32_t readU32BE(const uint8_t* ptr) {
    return (uint32_t)((ptr[0] << 24) | (ptr[1] << 16) | (ptr[2] << 8) | ptr[3]);
}

static uint64_t readU64BE(const uint8_t* ptr) {
    uint64_t val = 0;
    for (int i = 0; i < 8; ++i) {
        val = (val << 8) | ptr[i];
    }
    return val;
}

bool TmdParser::parse(const std::vector<uint8_t>& data) {
    contents.clear();
    cert1.clear();
    cert2.clear();

    if (data.size() < 0x200) {
        return false;
    }

    version = data[0x180];
    titleId = readU64BE(&data[0x18C]);
    titleVersion = readU16BE(&data[0x1DC]);
    contentCount = readU16BE(&data[0x1DE]);

    size_t start = 0;
    size_t stride = 0;
    size_t hashSize = 0;

    if (version == 1) { // Wii U
        start = 0xB04;
        stride = 0x30;
        hashSize = 0x20;
    } else if (version == 0) { // Wii / vWii
        start = 0x1E4;
        stride = 0x24;
        hashSize = 0x14;
    } else {
        return false;
    }

    if (data.size() < start + (size_t)contentCount * stride) {
        return false;
    }

    contents.resize(contentCount);
    for (uint32_t i = 0; i < contentCount; ++i) {
        const uint8_t* rec = &data[start + i * stride];
        contents[i].id = readU32BE(rec);
        contents[i].index = readU16BE(rec + 4);
        contents[i].type = readU16BE(rec + 6);
        contents[i].size = readU64BE(rec + 8);
        contents[i].hash.assign(rec + 16, rec + 16 + hashSize);
    }

    // Extract embedded certificates if present
    size_t lastEnd = start + (size_t)contentCount * stride;
    if (lastEnd < data.size()) {
        size_t rem = data.size() - lastEnd;
        if (rem >= 0x400) {
            cert1.assign(&data[lastEnd], &data[lastEnd + 0x400]);
            lastEnd += 0x400;
            rem -= 0x400;
        }
        if (rem >= 0x300) {
            cert2.assign(&data[lastEnd], &data[lastEnd + 0x300]);
        }
    }

    return true;
}

bool TmdParser::parseFile(const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;

    std::streamsize size = file.tellg();
    file.seekg(0, std::ios::beg);

    std::vector<uint8_t> buffer(size);
    if (!file.read((char*)buffer.data(), size)) {
        return false;
    }

    return parse(buffer);
}

uint64_t TmdParser::calculateTotalSize() const {
    uint64_t total = 0;
    for (const auto& c : contents) {
        total += c.size;
    }
    return total;
}
