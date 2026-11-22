#pragma once

#include <string>
#include <vector>
#include <functional>
#include <cstdint>

struct NusDownloadProgress {
    uint64_t currentBytes;
    uint64_t totalBytes;
};

class NusClient {
public:
    NusClient();
    ~NusClient();

    bool downloadFile(const std::string& titleId, const std::string& contentId, const std::string& outputPath, std::function<bool(const NusDownloadProgress&)> progressCb, std::string& errorMsg);

private:
    static size_t writeCallback(void* contents, size_t size, size_t nmemb, void* userp);
};
