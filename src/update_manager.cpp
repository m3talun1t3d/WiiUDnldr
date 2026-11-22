#include "update_manager.hpp"
#include <unordered_set>

UpdateManager& UpdateManager::getInstance() {
    static UpdateManager instance;
    return instance;
}

void UpdateManager::scanForUpdates() {
    m_availableUpdates.clear();
    m_installedTitleIds.clear();

    McpInstaller installer;
    std::string err;
    if (!installer.initialize(err)) {
        return;
    }

    installer.refreshInstalledTitles();
    const auto& idsSet = installer.getInstalledTitleIds();
    m_installedTitleIds.assign(idsSet.begin(), idsSet.end());

    TitleDatabase& db = TitleDatabase::getInstance();
    db.updateInstalledStatus(m_installedTitleIds);

    for (uint64_t tid : m_installedTitleIds) {
        uint64_t prefix = (tid >> 32) & 0xFFFFFFFF;
        if (prefix == 0x00050000) { // Base game
            uint64_t updateId = (0x0005000EULL << 32) | (tid & 0xFFFFFFFF);

            // An update is only valid if it exists in the official Title Database!
            // This prevents requesting non-existent updates (e.g. forwarders, VC games) that return 404
            const auto* updateItem = db.findByTitleId(updateId);
            if (!updateItem) {
                continue;
            }

            // Check if update is not already installed
            if (idsSet.find(updateId) == idsSet.end()) {
                UpdateItem item;
                item.baseTitleId = tid;
                item.updateTitleId = updateId;
                item.titleName = updateItem->name;
                item.keyType = updateItem->keyType;
                item.hasUpdate = true;
                m_availableUpdates.push_back(item);
            }
        }
    }
}

const std::vector<UpdateItem>& UpdateManager::getAvailableUpdates() const {
    return m_availableUpdates;
}

const std::vector<uint64_t>& UpdateManager::getInstalledTitleIds() const {
    return m_installedTitleIds;
}
