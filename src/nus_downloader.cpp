#include "nus_downloader.hpp"
#include "tmd.hpp"
#include "keygen.hpp"
#include <curl/curl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <vector>

struct FileDownloadContext {
    FILE* fp = nullptr;
    NusDownloader* downloader = nullptr;
    std::function<void(const NusDownloadTaskProgress&)> progressCb;
    NusDownloadTaskProgress* progress = nullptr;
    uint64_t baseOverallBytes = 0;
    std::chrono::steady_clock::time_point startTime;
    std::chrono::steady_clock::time_point lastUpdate;
};

static size_t curlWriteCallback(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<FileDownloadContext*>(userdata);
    if (!ctx || ctx->downloader->isCancelled()) {
        return 0; // Abort
    }

    size_t total = size * nmemb;
    if (ctx->fp) {
        return fwrite(ptr, 1, total, ctx->fp);
    }
    return 0;
}

static int curlXferInfoCallback(void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
    auto* ctx = static_cast<FileDownloadContext*>(clientp);
    if (!ctx || ctx->downloader->isCancelled()) {
        return 1; // Abort
    }

    if (ctx->progress) {
        ctx->progress->fileCurrentBytes = static_cast<uint64_t>(dlnow);
        if (dltotal > 0) {
            ctx->progress->fileTotalBytes = static_cast<uint64_t>(dltotal);
        }
        ctx->progress->overallCurrentBytes = ctx->baseOverallBytes + static_cast<uint64_t>(dlnow);

        auto now = std::chrono::steady_clock::now();
        double elapsedSec = std::chrono::duration<double>(now - ctx->startTime).count();
        if (elapsedSec > 0.1) {
            double bytesDownloaded = static_cast<double>(ctx->progress->overallCurrentBytes);
            ctx->progress->speedMBs = static_cast<float>((bytesDownloaded / (1024.0 * 1024.0)) / elapsedSec);
        }

        double updateElapsed = std::chrono::duration<double>(now - ctx->lastUpdate).count();
        if (updateElapsed > 0.05) { // Throttle callback to 20Hz to keep CPU free for downloading
            ctx->lastUpdate = now;
            if (ctx->progressCb) {
                ctx->progressCb(*ctx->progress);
            }
        }
    }
    return 0;
}

// Low-level socket option callback: expands Wii U TCP receive buffer to 512KB for max throughput
static int sockoptCallback([[maybe_unused]] void* clientp, curl_socket_t curlfd, [[maybe_unused]] curlsocktype purpose) {
    int recvSize = 512 * 1024; // 512 KB TCP receive window
    setsockopt(curlfd, SOL_SOCKET, SO_RCVBUF, (const char*)&recvSize, sizeof(recvSize));
    return CURL_SOCKOPT_OK;
}

static bool downloadSingleFile(CURL* curl,
                               const std::string& url,
                               const std::string& outputPath,
                               NusDownloader* downloader,
                               NusDownloadTaskProgress& progress,
                               uint64_t baseOverall,
                               std::chrono::steady_clock::time_point startTime,
                               std::function<void(const NusDownloadTaskProgress&)> progressCb,
                               std::string& errorMsg) {
    FileDownloadContext ctx;
    ctx.downloader = downloader;
    ctx.progress = &progress;
    ctx.progressCb = progressCb;
    ctx.baseOverallBytes = baseOverall;
    ctx.startTime = startTime;
    ctx.lastUpdate = startTime;

    ctx.fp = fopen(outputPath.c_str(), "wb");
    if (!ctx.fp) {
        errorMsg = "Failed to open destination: " + outputPath;
        return false;
    }

    // Allocate 512KB full sequential write buffer to eliminate SD card random write bottleneck
    std::vector<char> fileBuffer(512 * 1024);
    setvbuf(ctx.fp, fileBuffer.data(), _IOFBF, fileBuffer.size());

    // Configure persistent curl handle
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlXferInfoCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "m3talun1t3d");

    // Network throughput optimizations
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512 * 1024L); // 512 KB curl chunk buffer
    curl_easy_setopt(curl, CURLOPT_TCP_NODELAY, 1L);          // Disable Nagle algorithm
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, sockoptCallback);

    // SSL & Timeout safety
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);  // 1 KB/s minimum
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);     // 30 seconds timeout if stalled

    CURLcode res = curl_easy_perform(curl);
    fclose(ctx.fp);

    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);

    if (downloader->isCancelled()) {
        errorMsg = "Operation cancelled by user";
        return false;
    }

    if (res != CURLE_OK) {
        errorMsg = curl_easy_strerror(res);
        return false;
    }

    if (httpCode != 200 && httpCode != 206) {
        errorMsg = "HTTP error " + std::to_string(httpCode);
        return false;
    }

    return true;
}

// Download with automatic fallback across official Nintendo CDN endpoints
static bool downloadFromNus(CURL* curl,
                            const std::string& tidHex,
                            const std::string& subPath,
                            const std::string& outputPath,
                            NusDownloader* downloader,
                            NusDownloadTaskProgress& progress,
                            uint64_t baseOverall,
                            std::chrono::steady_clock::time_point startTime,
                            std::function<void(const NusDownloadTaskProgress&)> progressCb,
                            std::string& errorMsg) {
    static const char* DOMAINS[] = {
        "http://ccs.cdn.c.shop.nintendowifi.net/ccs/download/",
        "http://ccs.cdn.wup.shop.nintendo.net/ccs/download/"
    };

    for (int d = 0; d < 2; ++d) {
        if (downloader->isCancelled()) {
            errorMsg = "Operation cancelled by user";
            return false;
        }

        std::string fullUrl = std::string(DOMAINS[d]) + tidHex + "/" + subPath;
        std::string err;
        if (downloadSingleFile(curl, fullUrl, outputPath, downloader, progress, baseOverall, startTime, progressCb, err)) {
            return true;
        }
        errorMsg = err;
    }

    return false;
}

NusDownloader::NusDownloader() = default;
NusDownloader::~NusDownloader() = default;

void NusDownloader::cancel() {
    m_cancelled = true;
}

bool NusDownloader::isCancelled() const {
    return m_cancelled;
}

bool NusDownloader::downloadAndInstall(uint64_t titleId, 
                                     uint8_t keyType,
                                     InstallTarget target,
                                     const std::string& stagingLocalPath,
                                     const std::string& stagingMcpPath,
                                     std::function<void(const NusDownloadTaskProgress&)> progressCb,
                                     std::string& errorMsg) {
    m_cancelled = false;

    mkdir("fs:/vol/external01/install", 0777);
    mkdir(stagingLocalPath.c_str(), 0777);
    McpInstaller::cleanDirectory(stagingLocalPath);

    char tidHexBuf[17];
    snprintf(tidHexBuf, sizeof(tidHexBuf), "%016llx", (unsigned long long)titleId);
    std::string tidHex = tidHexBuf;

    NusDownloadTaskProgress progress;
    progress.statusMessage = "Downloading title metadata (TMD)...";
    progress.currentFileName = "title.tmd";
    progress.currentFileIndex = 1;
    progress.totalFiles = 1;
    if (progressCb) progressCb(progress);

    auto startTime = std::chrono::steady_clock::now();

    // Create a single persistent CURL handle to reuse HTTP/1.1 Keep-Alive across all chunks!
    CURL* curl = curl_easy_init();
    if (!curl) {
        errorMsg = "Failed to initialize libcurl";
        McpInstaller::cleanDirectory(stagingLocalPath);
        return false;
    }

    // 1. Download TMD with CDN fallback
    std::string tmdPath = stagingLocalPath + "/title.tmd";
    if (!downloadFromNus(curl, tidHex, "tmd", tmdPath, this, progress, 0, startTime, progressCb, errorMsg)) {
        curl_easy_cleanup(curl);
        McpInstaller::cleanDirectory(stagingLocalPath);
        return false;
    }

    if (isCancelled()) {
        curl_easy_cleanup(curl);
        McpInstaller::cleanDirectory(stagingLocalPath);
        errorMsg = "Cancelled";
        return false;
    }

    // 2. Parse TMD
    TmdParser tmd;
    if (!tmd.parseFile(tmdPath)) {
        curl_easy_cleanup(curl);
        McpInstaller::cleanDirectory(stagingLocalPath);
        errorMsg = "Failed to parse title.tmd";
        return false;
    }

    // Calculate total download files and overall bytes
    int downloadFileCount = 2; // TMD + TIK
    uint64_t totalDownloadBytes = tmd.calculateTotalSize();

    for (const auto& c : tmd.contents) {
        downloadFileCount++; // .app
        if (c.isHashed()) {
            downloadFileCount++; // .h3
        }
    }

    progress.totalFiles = downloadFileCount;
    progress.overallTotalBytes = totalDownloadBytes;

    // 3. Download or Generate Ticket
    progress.currentFileName = "title.tik";
    progress.currentFileIndex = 2;
    progress.statusMessage = "Obtaining ticket...";
    if (progressCb) progressCb(progress);

    std::string tikPath = stagingLocalPath + "/title.tik";
    std::string cetkErr;
    // Attempt official ticket download first
    bool cetkOk = downloadFromNus(curl, tidHex, "cetk", tikPath, this, progress, 0, startTime, nullptr, cetkErr);
    if (!cetkOk) {
        // Generate ticket with keygen
        uint8_t encryptedKey[16];
        if (!KeyGen::generateKey(titleId, keyType, encryptedKey)) {
            curl_easy_cleanup(curl);
            McpInstaller::cleanDirectory(stagingLocalPath);
            errorMsg = "Key generation failed for title " + tidHex;
            return false;
        }

        if (!KeyGen::generateTicket(tikPath, titleId, encryptedKey, tmd.titleVersion)) {
            curl_easy_cleanup(curl);
            McpInstaller::cleanDirectory(stagingLocalPath);
            errorMsg = "Failed to create title.tik";
            return false;
        }
    }

    if (isCancelled()) {
        curl_easy_cleanup(curl);
        McpInstaller::cleanDirectory(stagingLocalPath);
        errorMsg = "Cancelled";
        return false;
    }

    // 4. Generate Certificate
    std::string certPath = stagingLocalPath + "/title.cert";
    KeyGen::generateCert(certPath, tmd.cert1.data(), tmd.cert1.size(), tmd.cert2.data(), tmd.cert2.size());

    // 5. Download Contents (.app and .h3) with persistent Keep-Alive connection
    uint64_t baseOverall = 0;
    int currentFileNum = 2;

    for (const auto& content : tmd.contents) {
        if (isCancelled()) {
            curl_easy_cleanup(curl);
            McpInstaller::cleanDirectory(stagingLocalPath);
            errorMsg = "Cancelled";
            return false;
        }

        char chunkHex[9];
        snprintf(chunkHex, sizeof(chunkHex), "%08X", content.id);
        std::string chunkStr = chunkHex;

        // Download .h3 if hashed
        if (content.isHashed()) {
            currentFileNum++;
            progress.currentFileIndex = currentFileNum;
            progress.currentFileName = chunkStr + ".h3";
            progress.statusMessage = "Downloading " + progress.currentFileName;
            if (progressCb) progressCb(progress);

            std::string h3Path = stagingLocalPath + "/" + chunkStr + ".h3";
            std::string h3Err;
            if (!downloadFromNus(curl, tidHex, chunkStr + ".h3", h3Path, this, progress, baseOverall, startTime, progressCb, h3Err)) {
                curl_easy_cleanup(curl);
                McpInstaller::cleanDirectory(stagingLocalPath);
                errorMsg = "Failed downloading " + chunkStr + ".h3: " + h3Err;
                return false;
            }
        }

        // Download .app chunk
        currentFileNum++;
        progress.currentFileIndex = currentFileNum;
        progress.currentFileName = chunkStr + ".app";
        progress.statusMessage = "Downloading " + progress.currentFileName;
        if (progressCb) progressCb(progress);

        std::string appPath = stagingLocalPath + "/" + chunkStr + ".app";
        std::string appErr;
        if (!downloadFromNus(curl, tidHex, chunkStr, appPath, this, progress, baseOverall, startTime, progressCb, appErr)) {
            curl_easy_cleanup(curl);
            McpInstaller::cleanDirectory(stagingLocalPath);
            errorMsg = "Failed downloading " + chunkStr + ".app: " + appErr;
            return false;
        }

        baseOverall += content.size;
    }

    // Done downloading; cleanup curl handle before installation begins
    curl_easy_cleanup(curl);

    if (isCancelled()) {
        McpInstaller::cleanDirectory(stagingLocalPath);
        errorMsg = "Cancelled";
        return false;
    }

    // 6. Install Title via MCP
    progress.isInstalling = true;
    progress.statusMessage = "Installing package to " + std::string(target == InstallTarget::USB ? "USB Storage" : "NAND (System Memory)") + "...";
    progress.installPercent = 0;
    if (progressCb) progressCb(progress);

    McpInstaller installer;
    bool instOk = installer.installTitle(stagingMcpPath, target, [&](const InstallProgress& instProg) {
        progress.installPercent = instProg.percent;
        if (progressCb) progressCb(progress);
    }, errorMsg);

    // 7. Cleanup staging directory
    McpInstaller::cleanDirectory(stagingLocalPath);

    if (!instOk) {
        return false;
    }

    installer.addInstalledTitle(titleId);
    return true;
}
