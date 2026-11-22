#include "installer.hpp"
#include <coreinit/mcp.h>
#include <coreinit/ios.h>
#include <coreinit/memory.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstring>

#define MCP_COMMAND_INSTALL_ASYNC 0x81
#define MAX_INSTALL_PATH_LENGTH   0x27F

struct IosInstallContext {
    volatile int completed = 0;
    volatile uint32_t errorCode = 0;
};

static void IosInstallCallback(IOSError errorCode, void* priv_data) {
    auto* ctx = (IosInstallContext*)priv_data;
    if (ctx) {
        ctx->errorCode = (uint32_t)errorCode;
        ctx->completed = 1;
    }
}

McpInstaller::McpInstaller() = default;

McpInstaller::~McpInstaller() {
    shutdown();
}

bool McpInstaller::initialize(std::string& errorMsg) {
    if (m_mcpHandle >= 0) return true;

    m_mcpHandle = MCP_Open();
    if (m_mcpHandle < 0) {
        m_mcpHandle = IOS_Open("/dev/mcp", (IOSOpenMode)0);
    }

    if (m_mcpHandle < 0) {
        errorMsg = "Failed to open /dev/mcp handle";
        return false;
    }

    return true;
}

void McpInstaller::shutdown() {
    if (m_mcpHandle >= 0) {
        MCP_Close(m_mcpHandle);
        m_mcpHandle = -1;
    }
    m_installedTitleIds.clear();
}

bool McpInstaller::refreshInstalledTitles() {
    m_installedTitleIds.clear();
    std::string err;
    if (!initialize(err)) return false;

    int32_t count = MCP_TitleCount(m_mcpHandle);
    if (count <= 0) return false;

    uint32_t titlesRead = 0;
    uint32_t listSizeBytes = (uint32_t)count * sizeof(MCPTitleListType);
    auto* list = (MCPTitleListType*)OSAllocFromSystem(listSizeBytes, 0x40);
    if (!list) return false;

    memset(list, 0, listSizeBytes);
    MCPError res = MCP_TitleList(m_mcpHandle, &titlesRead, list, listSizeBytes);
    if (res == 0) {
        for (uint32_t i = 0; i < titlesRead; ++i) {
            m_installedTitleIds.insert(list[i].titleId);
        }
    }

    OSFreeToSystem(list);
    return true;
}

bool McpInstaller::isTitleInstalled(uint64_t titleId) const {
    if (titleId == 0) return false;
    return m_installedTitleIds.find(titleId) != m_installedTitleIds.end();
}

void McpInstaller::addInstalledTitle(uint64_t titleId) {
    if (titleId != 0) {
        m_installedTitleIds.insert(titleId);
    }
}

bool McpInstaller::installTitle(const std::string& sdCardPath,
                              InstallTarget target,
                              std::function<void(const InstallProgress& progress)> progressCb,
                              std::string& errorMsg) {
    if (!initialize(errorMsg)) {
        return false;
    }

    // Set destination device: 0 = NAND (MLC), 1 = USB Storage
    MCPInstallTarget targetVal = (target == InstallTarget::USB) ? MCP_INSTALL_TARGET_USB : MCP_INSTALL_TARGET_MLC;
    MCPError res = MCP_InstallSetTargetDevice(m_mcpHandle, targetVal);
    if (res != 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "MCP_InstallSetTargetDevice failed (0x%08X)", res);
        errorMsg = buf;
        return false;
    }

    // Also notify target USB setting (standard WUP Installer GX2 practice)
    MCP_InstallSetTargetUsb(m_mcpHandle, targetVal);

    // Allocate 0x40-aligned system memory required for IOS IPC / DMA
    auto* mcpInstallInfo = (MCPInstallProgress*)OSAllocFromSystem(sizeof(MCPInstallProgress), 0x40);
    auto* mcpInstallPath = (char*)OSAllocFromSystem(MAX_INSTALL_PATH_LENGTH, 0x40);
    auto* mcpPathInfoVector = (IOSVec*)OSAllocFromSystem(sizeof(IOSVec), 0x40);

    if (!mcpInstallInfo || !mcpInstallPath || !mcpPathInfoVector) {
        errorMsg = "Failed to allocate system memory for MCP installation";
        if (mcpInstallInfo) OSFreeToSystem(mcpInstallInfo);
        if (mcpInstallPath) OSFreeToSystem(mcpInstallPath);
        if (mcpPathInfoVector) OSFreeToSystem(mcpPathInfoVector);
        return false;
    }

    memset(mcpInstallInfo, 0, sizeof(MCPInstallProgress));
    memset(mcpInstallPath, 0, MAX_INSTALL_PATH_LENGTH);
    strncpy(mcpInstallPath, sdCardPath.c_str(), MAX_INSTALL_PATH_LENGTH - 1);

    mcpPathInfoVector[0].vaddr = mcpInstallPath;
    mcpPathInfoVector[0].len = MAX_INSTALL_PATH_LENGTH;
    mcpPathInfoVector[0].paddr = nullptr;

    IosInstallContext ctx;
    ctx.completed = 0;
    ctx.errorCode = 0;

    IOSError ioRes = IOS_IoctlvAsync(m_mcpHandle, MCP_COMMAND_INSTALL_ASYNC, 1, 0,
                                     mcpPathInfoVector, (IOSAsyncCallbackFn)IosInstallCallback, &ctx);
    if (ioRes != 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "IOS_IoctlvAsync failed (0x%08X)", ioRes);
        errorMsg = buf;
        OSFreeToSystem(mcpInstallInfo);
        OSFreeToSystem(mcpInstallPath);
        OSFreeToSystem(mcpPathInfoVector);
        return false;
    }

    // Polling progress loop
    InstallProgress progress;
    progress.inProgress = true;

    while (!ctx.completed) {
        MCPError progRes = MCP_InstallGetProgress(m_mcpHandle, mcpInstallInfo);
        if (progRes == 0) {
            progress.installedBytes = mcpInstallInfo->sizeProgress;
            progress.totalBytes = mcpInstallInfo->sizeTotal;
            if (mcpInstallInfo->sizeTotal > 0) {
                progress.percent = (uint32_t)((mcpInstallInfo->sizeProgress * 100) / mcpInstallInfo->sizeTotal);
            } else {
                progress.percent = 0;
            }
        }

        if (progressCb) {
            progressCb(progress);
        }

        OSSleepTicks(OSMillisecondsToTicks(50));
    }

    // Capture completion status
    uint32_t finalErr = ctx.errorCode;

    OSFreeToSystem(mcpInstallInfo);
    OSFreeToSystem(mcpInstallPath);
    OSFreeToSystem(mcpPathInfoVector);

    if (finalErr != 0) {
        char buf[64];
        snprintf(buf, sizeof(buf), "MCP Install failed (0x%08X)", finalErr);
        errorMsg = buf;
        return false;
    }

    progress.inProgress = false;
    progress.finished = true;
    progress.percent = 100;
    if (progressCb) {
        progressCb(progress);
    }

    return true;
}

bool McpInstaller::cleanDirectory(const std::string& path) {
    DIR* dir = opendir(path.c_str());
    if (!dir) return false;

    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;

        std::string fullPath = path + "/" + ent->d_name;
        struct stat st;
        if (stat(fullPath.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                cleanDirectory(fullPath);
            } else {
                unlink(fullPath.c_str());
            }
        }
    }
    closedir(dir);
    return true;
}
