#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <functional>

enum TitleCategory : uint8_t {
    CAT_ALL = 255,
    CAT_WIIU = 0,
    CAT_WII = 1,
    CAT_GAMECUBE = 2,
    CAT_N64 = 3,
    CAT_GBA = 4,
    CAT_NDS = 5,
    CAT_SNES = 6,
    CAT_NES = 7,
    CAT_VC_OTHER = 8,
    CAT_UPDATE = 9,
    CAT_DLC = 10,
    CAT_DEMO = 11,
    CAT_SYSTEM = 12
};

enum TitleRegion : uint8_t {
    REGION_ALL = 0,
    REGION_JPN = 1,
    REGION_USA = 2,
    REGION_EUR = 4
};

struct TitleEntryItem {
    std::string name;
    uint64_t titleId = 0;
    uint8_t category = 0;
    uint8_t region = 0;
    uint8_t keyType = 0;
    bool isInstalled = false;
    bool updateAvailable = false;
    uint16_t installedVersion = 0;
    uint16_t latestVersion = 0;
};

class TitleDatabase {
public:
    static TitleDatabase& getInstance();

    void initialize();
    bool updateFromNetwork(std::function<void(float progress)> progressCb, std::string& errorMsg);

    const std::vector<TitleEntryItem>& getAllTitles() const;
    std::vector<const TitleEntryItem*> filterTitles(const std::string& searchQuery, uint8_t categoryFilter, uint8_t regionFilter) const;

    const TitleEntryItem* findByTitleId(uint64_t titleId) const;
    const TitleEntryItem* findUpdateForTitleId(uint64_t baseTitleId) const;

    void updateInstalledStatus(const std::vector<uint64_t>& installedTitleIds);

private:
    TitleDatabase() = default;
    std::vector<TitleEntryItem> m_titles;
};
