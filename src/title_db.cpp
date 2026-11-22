#include "title_db.hpp"
#include "title_db_data.hpp"
#include <algorithm>
#include <cctype>
#include <unordered_set>

static std::string toLower(const std::string& str) {
    std::string lower = str;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return std::tolower(c);
    });
    return lower;
}

TitleDatabase& TitleDatabase::getInstance() {
    static TitleDatabase instance;
    return instance;
}

void TitleDatabase::initialize() {
    m_titles.clear();
    m_titles.reserve(EMBEDDED_TITLES_COUNT);

    for (uint32_t i = 0; i < EMBEDDED_TITLES_COUNT; ++i) {
        const auto& emb = EMBEDDED_TITLES[i];
        TitleEntryItem item;
        item.name = emb.name;
        item.titleId = emb.titleId;
        item.category = emb.category;
        item.region = emb.region;
        item.keyType = emb.keyType;
        item.isInstalled = false;
        item.updateAvailable = false;
        m_titles.push_back(item);
    }
}

const std::vector<TitleEntryItem>& TitleDatabase::getAllTitles() const {
    return m_titles;
}

std::vector<const TitleEntryItem*> TitleDatabase::filterTitles(const std::string& searchQuery, uint8_t categoryFilter, uint8_t regionFilter) const {
    std::vector<const TitleEntryItem*> results;
    std::string q = toLower(searchQuery);

    for (const auto& item : m_titles) {
        if (categoryFilter != CAT_ALL && item.category != categoryFilter) {
            continue;
        }

        if (regionFilter != REGION_ALL && !(item.region & regionFilter)) {
            continue;
        }

        if (!q.empty()) {
            std::string nameLower = toLower(item.name);
            char hexBuf[20];
            snprintf(hexBuf, sizeof(hexBuf), "%016llx", (unsigned long long)item.titleId);
            std::string hexStr = hexBuf;

            if (nameLower.find(q) == std::string::npos && hexStr.find(q) == std::string::npos) {
                continue;
            }
        }

        results.push_back(&item);
    }

    return results;
}

const TitleEntryItem* TitleDatabase::findByTitleId(uint64_t titleId) const {
    for (const auto& item : m_titles) {
        if (item.titleId == titleId) {
            return &item;
        }
    }
    return nullptr;
}

const TitleEntryItem* TitleDatabase::findUpdateForTitleId(uint64_t baseTitleId) const {
    uint64_t prefix = (baseTitleId >> 32) & 0xFFFFFFFF;
    if (prefix == 0x00050000) {
        uint64_t updateId = (0x0005000EULL << 32) | (baseTitleId & 0xFFFFFFFF);
        return findByTitleId(updateId);
    }
    return nullptr;
}

void TitleDatabase::updateInstalledStatus(const std::vector<uint64_t>& installedTitleIds) {
    std::unordered_set<uint64_t> installedSet(installedTitleIds.begin(), installedTitleIds.end());

    for (auto& item : m_titles) {
        item.isInstalled = (installedSet.find(item.titleId) != installedSet.end());
    }

    // Now check for available updates for installed games
    for (auto& item : m_titles) {
        uint64_t prefix = (item.titleId >> 32) & 0xFFFFFFFF;
        if (prefix == 0x00050000 && item.isInstalled) {
            uint64_t updateId = (0x0005000EULL << 32) | (item.titleId & 0xFFFFFFFF);
            // If the update exists in database and is not installed yet
            if (installedSet.find(updateId) == installedSet.end()) {
                if (findByTitleId(updateId) != nullptr) {
                    item.updateAvailable = true;
                }
            } else {
                item.updateAvailable = false;
            }
        }
    }
}
