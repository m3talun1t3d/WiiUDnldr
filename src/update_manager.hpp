#pragma once

#include <vector>
#include <string>
#include <cstdint>
#include "installer.hpp"
#include "title_db.hpp"

struct UpdateItem {
    std::string titleName;
    uint64_t baseTitleId = 0;
    uint64_t updateTitleId = 0;
    uint8_t keyType = 0;
    uint16_t currentVersion = 0;
    uint16_t latestVersion = 0;
    bool hasUpdate = false;
};

class UpdateManager {
public:
    static UpdateManager& getInstance();

    void scanForUpdates();
    const std::vector<UpdateItem>& getAvailableUpdates() const;
    const std::vector<uint64_t>& getInstalledTitleIds() const;

private:
    UpdateManager() = default;
    std::vector<UpdateItem> m_availableUpdates;
    std::vector<uint64_t> m_installedTitleIds;
};
