#pragma once

#include <string>
#include <functional>
#include <cstdint>
#include <unordered_set>
#include "config.hpp"

struct InstallProgress {
    uint32_t percent = 0;
    uint64_t installedBytes = 0;
    uint64_t totalBytes = 0;
    bool inProgress = false;
    bool finished = false;
    int32_t errorCode = 0;
};

class McpInstaller {
public:
    McpInstaller();
    ~McpInstaller();

    bool initialize(std::string& errorMsg);
    void shutdown();

    bool refreshInstalledTitles();
    bool isTitleInstalled(uint64_t titleId) const;
    void addInstalledTitle(uint64_t titleId);
    const std::unordered_set<uint64_t>& getInstalledTitleIds() const { return m_installedTitleIds; }

    bool installTitle(const std::string& sdCardPath,
                      InstallTarget target,
                      std::function<void(const InstallProgress& progress)> progressCb,
                      std::string& errorMsg);

    static bool cleanDirectory(const std::string& path);

private:
    int m_mcpHandle = -1;
    std::unordered_set<uint64_t> m_installedTitleIds;
};
