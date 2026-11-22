#pragma once

#include <string>
#include <functional>
#include <cstdint>
#include <atomic>
#include "installer.hpp"

struct NusDownloadTaskProgress {
    std::string currentFileName;
    int currentFileIndex = 0;
    int totalFiles = 0;
    uint64_t fileCurrentBytes = 0;
    uint64_t fileTotalBytes = 0;
    uint64_t overallCurrentBytes = 0;
    uint64_t overallTotalBytes = 0;
    float speedMBs = 0.0f;
    uint32_t installPercent = 0;
    std::string statusMessage;
    bool isInstalling = false;
};

class NusDownloader {
public:
    NusDownloader();
    ~NusDownloader();

    void cancel();
    bool isCancelled() const;

    bool downloadAndInstall(uint64_t titleId, 
                           uint8_t keyType,
                           InstallTarget target,
                           const std::string& stagingLocalPath,
                           const std::string& stagingMcpPath,
                           std::function<void(const NusDownloadTaskProgress&)> progressCb,
                           std::string& errorMsg);

private:
    std::atomic<bool> m_cancelled{false};
};
