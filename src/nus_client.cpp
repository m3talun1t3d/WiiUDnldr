#include "nus_client.hpp"
#include <curl/curl.h>
#include <cstdio>
#include <iostream>
#include <fstream>

struct CurlContext {
    std::ofstream file;
    std::function<bool(const NusDownloadProgress&)> progressCb;
    bool cancelled = false;
};

NusClient::NusClient() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

NusClient::~NusClient() {
    curl_global_cleanup();
}

size_t NusClient::writeCallback(void* contents, size_t size, size_t nmemb, void* userp) {
    CurlContext* ctx = static_cast<CurlContext*>(userp);
    size_t totalSize = size * nmemb;
    
    if (ctx->cancelled) {
        return 0; // Abort download
    }

    if (ctx->file.is_open()) {
        ctx->file.write(static_cast<const char*>(contents), totalSize);
        return totalSize;
    }
    return 0;
}

static int progressCallback(void* clientp, curl_off_t dltotal, curl_off_t dlnow, [[maybe_unused]] curl_off_t ultotal, [[maybe_unused]] curl_off_t ulnow) {
    CurlContext* ctx = static_cast<CurlContext*>(clientp);
    if (ctx && ctx->progressCb) {
        NusDownloadProgress prog;
        prog.currentBytes = static_cast<uint64_t>(dlnow);
        prog.totalBytes = static_cast<uint64_t>(dltotal);
        if (!ctx->progressCb(prog)) {
            ctx->cancelled = true;
            return 1; // Non-zero return aborts transfer
        }
    }
    return 0;
}

bool NusClient::downloadFile(const std::string& titleId, const std::string& contentId, const std::string& outputPath, std::function<bool(const NusDownloadProgress&)> progressCb, std::string& errorMsg) {
    CURL* curl = curl_easy_init();
    if (!curl) {
        errorMsg = "Failed to initialize libcurl";
        return false;
    }

    std::string url = "http://ccs.cdn.wup.shop.nintendo.net/ccs/download/" + titleId + "/" + contentId;

    CurlContext ctx;
    ctx.progressCb = progressCb;
    ctx.file.open(outputPath, std::ios::binary);

    if (!ctx.file.is_open()) {
        errorMsg = "Failed to open output file: " + outputPath;
        curl_easy_cleanup(curl);
        return false;
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progressCallback);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);

    // Disable SSL verification for now to ensure it works smoothly
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);

    CURLcode res = curl_easy_perform(curl);
    
    ctx.file.close();
    
    if (res != CURLE_OK) {
        if (ctx.cancelled) {
            errorMsg = "Download cancelled by user.";
        } else {
            errorMsg = curl_easy_strerror(res);
        }
        curl_easy_cleanup(curl);
        return false;
    }

    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    curl_easy_cleanup(curl);

    if (http_code != 200 && http_code != 206) {
        errorMsg = "HTTP Error: " + std::to_string(http_code);
        return false;
    }

    return true;
}
