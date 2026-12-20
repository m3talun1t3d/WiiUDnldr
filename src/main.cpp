#include <SDL.h>
#include <whb/proc.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <coreinit/energysaver.h>
#include <curl/curl.h>

extern "C" {
    void socket_lib_init(void);
    void socket_lib_finish(void);
}

#include "imgui.h"
#include "backends/imgui_impl_sdl2.h"
#include "backends/imgui_impl_sdlrenderer2.h"

#include "title_db.hpp"
#include "nus_downloader.hpp"
#include "update_manager.hpp"
#include "installer.hpp"
#include "embedded_font.hpp"
#include "embedded_logo.hpp"

#include <vector>
#include <string>
#include <mutex>
#include <memory>
#include <cstdio>
#include <algorithm>

static const char* STAGING_LOCAL = "fs:/vol/external01/install/wup_temp";
static const char* STAGING_MCP   = "/vol/app_sd/install/wup_temp";

enum class ActiveTaskState {
    IDLE,
    DOWNLOADING,
    INSTALLING,
    COMPLETE,
    ERROR_STATE
};

struct QueuedTask {
    std::string name;
    uint64_t titleId = 0;
    uint8_t keyType = 0;
    InstallTarget target = InstallTarget::USB;
};

struct QueueManager {
    std::mutex mtx;
    std::vector<QueuedTask> tasks;
    int currentTaskIndex = 0;
    ActiveTaskState state = ActiveTaskState::IDLE;
    NusDownloadTaskProgress progress;
    std::string currentTitleName;
    uint64_t currentTitleId = 0;
    InstallTarget currentTarget = InstallTarget::USB;
    std::string errorMessage;
    std::unique_ptr<NusDownloader> currentDownloader;
    bool stopRequested = false;
};

static QueueManager g_queue;

// Native Wii U OSThread worker on Core 0 with dedicated 256KB stack
static OSThread g_workerOSThread;
alignas(8) static uint8_t g_workerStack[0x40000]; // 256 KB
static bool g_workerThreadActive = false;

static int32_t workerThreadEntry([[maybe_unused]] int32_t argc, [[maybe_unused]] void* argv) {

    while (true) {
        QueuedTask task;
        int idx = 0;
        int total = 0;

        {
            std::lock_guard<std::mutex> lk(g_queue.mtx);
            if (g_queue.stopRequested) {
                break;
            }
            if (g_queue.currentTaskIndex >= (int)g_queue.tasks.size()) {
                if (!g_queue.tasks.empty() && g_queue.state != ActiveTaskState::ERROR_STATE) {
                    g_queue.state = ActiveTaskState::COMPLETE;
                    g_queue.progress.statusMessage = "All queued tasks completed successfully!";
                }
                g_workerThreadActive = false; // Mark inactive before exiting while holding lock
                break; // Exit the loop because there are no more tasks
            }

            task = g_queue.tasks[g_queue.currentTaskIndex];
            idx = g_queue.currentTaskIndex + 1;
            total = (int)g_queue.tasks.size();
            g_queue.currentTitleName = task.name;
            g_queue.currentTitleId = task.titleId;
            g_queue.currentTarget = task.target;
            if (g_queue.state != ActiveTaskState::DOWNLOADING && g_queue.state != ActiveTaskState::INSTALLING) {
                g_queue.state = ActiveTaskState::DOWNLOADING;
            }
            g_queue.progress = NusDownloadTaskProgress();
            g_queue.currentDownloader = std::make_unique<NusDownloader>();
        }

        std::string err;
        char prefix[48];
        if (total > 1) {
            snprintf(prefix, sizeof(prefix), "[%d/%d] ", idx, total);
        } else {
            prefix[0] = '\0';
        }

        bool ok = g_queue.currentDownloader->downloadAndInstall(
            task.titleId, task.keyType, task.target,
            STAGING_LOCAL, STAGING_MCP,
            [&](const NusDownloadTaskProgress& prog) {
                std::lock_guard<std::mutex> lk(g_queue.mtx);
                g_queue.progress = prog;
                if (total > 1) {
                    g_queue.progress.statusMessage = std::string(prefix) + prog.statusMessage;
                }
                if (prog.isInstalling) {
                    g_queue.state = ActiveTaskState::INSTALLING;
                }
            }, err);

        {
            std::lock_guard<std::mutex> lk(g_queue.mtx);
            if (!ok) {
                if (g_queue.stopRequested) {
                    g_queue.state = ActiveTaskState::IDLE;
                } else {
                    g_queue.state = ActiveTaskState::ERROR_STATE;
                    g_queue.errorMessage = err;
                }
                g_workerThreadActive = false; // Mark inactive on error/cancel
                break;
            } else {
                g_queue.currentTaskIndex++;
            }
        }
    }

    UpdateManager::getInstance().scanForUpdates();

    return 0;
}

static void launchWorkerThread() {
    if (g_workerThreadActive) {
        OSJoinThread(&g_workerOSThread, nullptr);
        g_workerThreadActive = false;
    }

    g_workerThreadActive = true;
    OSCreateThread(&g_workerOSThread,
                   (OSThreadEntryPointFn)workerThreadEntry,
                   0, nullptr,
                   g_workerStack + sizeof(g_workerStack),
                   sizeof(g_workerStack),
                   16,
                   OS_THREAD_ATTRIB_AFFINITY_CPU0);
    OSResumeThread(&g_workerOSThread);
}

static void enqueueTask(const std::string& name, uint64_t titleId, uint8_t keyType, InstallTarget target) {
    std::lock_guard<std::mutex> lk(g_queue.mtx);

    // If the queue was previously completed or errored out, or idle, reset it before adding new tasks
    if (g_queue.state == ActiveTaskState::COMPLETE || g_queue.state == ActiveTaskState::ERROR_STATE || g_queue.state == ActiveTaskState::IDLE) {
        if (!g_workerThreadActive) {
            g_queue.tasks.clear();
            g_queue.currentTaskIndex = 0;
        }
        g_queue.state = ActiveTaskState::DOWNLOADING;
        g_queue.stopRequested = false;
        g_queue.errorMessage.clear();
    }

    QueuedTask t;
    t.name = name;
    t.titleId = titleId;
    t.keyType = keyType;
    t.target = target;
    g_queue.tasks.push_back(t);

    // Check if there's an update for this title in the database
    const auto* updateInfo = TitleDatabase::getInstance().findUpdateForTitleId(titleId);
    if (updateInfo) {
        QueuedTask tu;
        tu.name = updateInfo->name + " (Update)";
        tu.titleId = updateInfo->titleId;
        tu.keyType = updateInfo->keyType;
        tu.target = target;
        g_queue.tasks.push_back(tu);
    }

    if (!g_workerThreadActive) {
        launchWorkerThread();
    }
}

static void startUpdateAllTasks(InstallTarget target) {
    std::lock_guard<std::mutex> lk(g_queue.mtx);

    const auto& updates = UpdateManager::getInstance().getAvailableUpdates();
    if (updates.empty()) return;

    if (g_queue.state == ActiveTaskState::COMPLETE || g_queue.state == ActiveTaskState::ERROR_STATE || g_queue.state == ActiveTaskState::IDLE) {
        if (!g_workerThreadActive) {
            g_queue.tasks.clear();
            g_queue.currentTaskIndex = 0;
        }
        g_queue.state = ActiveTaskState::DOWNLOADING;
        g_queue.stopRequested = false;
        g_queue.errorMessage.clear();
    }

    for (const auto& up : updates) {
        QueuedTask t;
        t.name = up.titleName;
        t.titleId = up.updateTitleId;
        t.keyType = up.keyType;
        t.target = target;
        g_queue.tasks.push_back(t);
    }

    if (!g_workerThreadActive) {
        launchWorkerThread();
    }
}

static void cancelActiveQueue() {
    std::lock_guard<std::mutex> lk(g_queue.mtx);
    g_queue.stopRequested = true;
    if (g_queue.currentDownloader) {
        g_queue.currentDownloader->cancel();
    }
}

static const char* getCategoryName(uint8_t cat) {
    switch (cat) {
        case CAT_WIIU: return "Wii U";
        case CAT_WII: return "Wii";
        case CAT_GAMECUBE: return "GameCube";
        case CAT_N64: return "Nintendo 64";
        case CAT_GBA: return "Game Boy Advance";
        case CAT_NDS: return "Nintendo DS";
        case CAT_SNES: return "Super Nintendo";
        case CAT_NES: return "NES";
        case CAT_VC_OTHER: return "VC Retro";
        case CAT_UPDATE: return "Update";
        case CAT_DLC: return "DLC";
        case CAT_DEMO: return "Demo";
        case CAT_SYSTEM: return "System";
        default: return "Other";
    }
}

static const char* getRegionName(uint8_t reg) {
    if (reg & REGION_USA) return "USA";
    if (reg & REGION_EUR) return "EUR";
    if (reg & REGION_JPN) return "JPN";
    return "ALL";
}

int main([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    WHBProcInit();
    IMDisableAPD();

    // 1. Initialize Wii U BSD Socket library (crucial for network calls!)
    socket_lib_init();

    // 2. Initialize libcurl globally
    curl_global_init(CURL_GLOBAL_ALL);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_JOYSTICK) < 0) {
        curl_global_cleanup();
        socket_lib_finish();
        IMEnableAPD();
        WHBProcShutdown();
        return -1;
    }

    int winW = 1280;
    int winH = 720;

    SDL_Window* window = SDL_CreateWindow("WiiUDnldr",
                                          SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                          winW, winH,
                                          SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN);
    if (!window) {
        SDL_Quit();
        curl_global_cleanup();
        socket_lib_finish();
        IMEnableAPD();
        WHBProcShutdown();
        return -1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        SDL_DestroyWindow(window);
        SDL_Quit();
        curl_global_cleanup();
        socket_lib_finish();
        IMEnableAPD();
        WHBProcShutdown();
        return -1;
    }

    // Load embedded WiiUDnldr logo texture
    SDL_Texture* logoTexture = SDL_CreateTexture(renderer,
                                                 SDL_PIXELFORMAT_RGBA32,
                                                 SDL_TEXTUREACCESS_STATIC,
                                                 EMBEDDED_LOGO_WIDTH,
                                                 EMBEDDED_LOGO_HEIGHT);
    if (logoTexture) {
        SDL_UpdateTexture(logoTexture, nullptr, EMBEDDED_LOGO_PIXELS, EMBEDDED_LOGO_WIDTH * 4);
        SDL_SetTextureBlendMode(logoTexture, SDL_BLENDMODE_BLEND);
    }

    std::vector<SDL_GameController*> controllers;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            controllers.push_back(SDL_GameControllerOpen(i));
        }
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

    // Load bold 30px title font and 22px subtitle font with subpixel snapping
    ImFontConfig fontCfg;
    fontCfg.FontDataOwnedByAtlas = false;
    fontCfg.OversampleH = 1;
    fontCfg.OversampleV = 1;
    fontCfg.PixelSnapH = true;

    ImFont* fontTitle = io.Fonts->AddFontFromMemoryTTF(
        (void*)EMBEDDED_FONT_ROBOTO,
        (int)EMBEDDED_FONT_ROBOTO_SIZE,
        30.0f,
        &fontCfg
    );

    ImFont* fontSub = io.Fonts->AddFontFromMemoryTTF(
        (void*)EMBEDDED_FONT_ROBOTO,
        (int)EMBEDDED_FONT_ROBOTO_SIZE,
        22.0f,
        &fontCfg
    );

    io.FontDefault = fontTitle;

    // Sizing and styling
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(1.4f);
    style.WindowRounding = 0.0f;
    style.WindowBorderSize = 0.0f;
    style.FrameRounding = 6.0f;
    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(10, 7);
    style.ItemSpacing = ImVec2(10, 8);
    style.ScrollbarSize = 24.0f;
    style.GrabMinSize = 22.0f;

    // Vibrant high-contrast dark theme
    style.Colors[ImGuiCol_Text] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.72f, 0.76f, 0.82f, 1.00f);
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.12f, 0.15f, 1.00f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.14f, 0.15f, 0.18f, 1.00f);
    style.Colors[ImGuiCol_Border] = ImVec4(0.28f, 0.32f, 0.40f, 0.80f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.18f, 0.21f, 0.27f, 1.00f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.25f, 0.30f, 0.38f, 1.00f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.20f, 0.38f, 0.65f, 1.00f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.48f, 0.78f, 1.00f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.18f, 0.44f, 0.80f, 1.00f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.25f, 0.54f, 0.94f, 1.00f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.14f, 0.34f, 0.64f, 1.00f);
    style.Colors[ImGuiCol_Tab] = ImVec4(0.15f, 0.18f, 0.24f, 1.00f);
    style.Colors[ImGuiCol_TabSelected] = ImVec4(0.22f, 0.48f, 0.86f, 1.00f);
    style.Colors[ImGuiCol_TabHovered] = ImVec4(0.28f, 0.55f, 0.92f, 1.00f);
    style.Colors[ImGuiCol_TableHeaderBg] = ImVec4(0.16f, 0.22f, 0.30f, 1.00f);
    style.Colors[ImGuiCol_TableRowBg] = ImVec4(0.10f, 0.11f, 0.14f, 1.00f);
    style.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(0.14f, 0.16f, 0.20f, 1.00f);

    ImGui_ImplSDL2_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer2_Init(renderer);

    // Initialize title database and scan for updates
    TitleDatabase& db = TitleDatabase::getInstance();
    db.initialize();

    UpdateManager& updateMgr = UpdateManager::getInstance();
    updateMgr.scanForUpdates();

    // UI state
    char searchBuf[64] = "";
    int categoryIndex = 0;
    int regionIndex = 0;
    InstallTarget defaultTarget = InstallTarget::USB;

    char manualTitleIdBuf[20] = "000500001010EC00";
    char manualKeyTypeBuf[8] = "0";

    const char* categoryLabels[] = {
        "All Categories",
        "Wii U Games",
        "Wii Games",
        "GameCube Injects",
        "Nintendo 64 (N64)",
        "Game Boy Advance (GBA)",
        "Nintendo DS (NDS)",
        "Super Nintendo (SNES)",
        "Nintendo (NES)",
        "Virtual Console Other",
        "Updates & Patches",
        "DLC (Downloadable Content)",
        "Demos"
    };

    const uint8_t categoryValues[] = {
        CAT_ALL,
        CAT_WIIU,
        CAT_WII,
        CAT_GAMECUBE,
        CAT_N64,
        CAT_GBA,
        CAT_NDS,
        CAT_SNES,
        CAT_NES,
        CAT_VC_OTHER,
        CAT_UPDATE,
        CAT_DLC,
        CAT_DEMO
    };

    const char* regionLabels[] = { "All Regions", "USA", "EUR", "JPN" };
    const uint8_t regionValues[] = { REGION_ALL, REGION_USA, REGION_EUR, REGION_JPN };

    bool running = true;
    while (WHBProcIsRunning() && running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                running = false;
            } else if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                if (event.cbutton.button == SDL_CONTROLLER_BUTTON_X) {
                    defaultTarget = (defaultTarget == InstallTarget::USB) ? InstallTarget::NAND : InstallTarget::USB;
                }
            }
        }

        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        ImVec2 dispSize = io.DisplaySize;
        if (dispSize.x < 100) dispSize = ImVec2((float)winW, (float)winH);

        // Fullscreen window matching display
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(dispSize, ImGuiCond_Always);

        ImGui::Begin("WiiUDnldr", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_MenuBar);

        // Header Menu Bar with WiiUDnldr logo
        if (ImGui::BeginMenuBar()) {
            if (logoTexture) {
                ImGui::Image((ImTextureID)logoTexture, ImVec2(30, 30));
                ImGui::SameLine();
            }
            ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "WiiUDnldr");
            ImGui::SameLine();
            ImGui::TextDisabled("|");
            ImGui::SameLine();

            if (ImGui::SmallButton(defaultTarget == InstallTarget::USB ? "Target: [USB Storage] (Press X to switch)" : "Target: [NAND Memory] (Press X to switch)")) {
                defaultTarget = (defaultTarget == InstallTarget::USB) ? InstallTarget::NAND : InstallTarget::USB;
            }

            ImGui::SameLine();
            ImGui::TextDisabled("| Titles: %u | Updates: %u", (unsigned int)db.getAllTitles().size(), (unsigned int)updateMgr.getAvailableUpdates().size());
            ImGui::EndMenuBar();
        }

        if (ImGui::BeginTabBar("MainTabs")) {
            // TAB 1: BROWSE TITLES
            if (ImGui::BeginTabItem("Browse Titles")) {
                ImGui::Spacing();

                // Filters row with spacious controls
                ImGui::SetNextItemWidth(340);
                ImGui::InputTextWithHint("##Search", "Search title or ID...", searchBuf, IM_ARRAYSIZE(searchBuf));
                ImGui::SameLine();

                ImGui::SetNextItemWidth(280);
                ImGui::Combo("##Category", &categoryIndex, categoryLabels, IM_ARRAYSIZE(categoryLabels));
                ImGui::SameLine();

                ImGui::SetNextItemWidth(140);
                ImGui::Combo("##Region", &regionIndex, regionLabels, IM_ARRAYSIZE(regionLabels));
                ImGui::SameLine();

                if (ImGui::Button("Reset", ImVec2(100, 0))) {
                    searchBuf[0] = '\0';
                    categoryIndex = 0;
                    regionIndex = 0;
                }

                ImGui::Separator();

                uint8_t selectedCat = categoryValues[categoryIndex];
                uint8_t selectedReg = regionValues[regionIndex];
                auto filtered = db.filterTitles(searchBuf, selectedCat, selectedReg);

                ImGui::TextDisabled("Showing %u matching titles:", (unsigned int)filtered.size());

                ImVec2 listSize = ImVec2(-1, dispSize.y - 200);
                if (ImGui::BeginTable("TitlesTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, listSize)) {
                    ImGui::TableSetupColumn("Title Information", ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 180);
                    ImGui::TableSetupColumn("Install Action", ImGuiTableColumnFlags_WidthFixed, 240);
                    ImGui::TableHeadersRow();

                    for (size_t i = 0; i < filtered.size(); ++i) {
                        const auto* item = filtered[i];
                        ImGui::TableNextRow();

                        // Col 0: Title Name (30px Bold) + Subtitle (22px)
                        ImGui::TableSetColumnIndex(0);
                        ImGui::TextUnformatted(item->name.c_str());

                        ImGui::PushFont(fontSub);
                        char subBuf[96];
                        snprintf(subBuf, sizeof(subBuf), "[%s]  Region: %s  |  Title ID: %016llX",
                                 getCategoryName(item->category),
                                 getRegionName(item->region),
                                 (unsigned long long)item->titleId);
                        ImGui::TextColored(ImVec4(0.70f, 0.75f, 0.85f, 1.0f), "%s", subBuf);
                        ImGui::PopFont();

                        // Col 1: Status
                        ImGui::TableSetColumnIndex(1);
                        if (item->isInstalled) {
                            if (item->updateAvailable) {
                                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "[UPDATE AVAIL]");
                            } else {
                                ImGui::TextColored(ImVec4(0.25f, 1.0f, 0.4f, 1.0f), "[INSTALLED]");
                            }
                        } else {
                            ImGui::TextColored(ImVec4(0.60f, 0.65f, 0.70f, 1.0f), "Not Installed");
                        }

                        // Col 2: Action Buttons
                        ImGui::TableSetColumnIndex(2);
                        ImGui::PushID((int)i);



                        
                        if (ImGui::Button("USB", ImVec2(106, 42))) {
                            enqueueTask(item->name, item->titleId, item->keyType, InstallTarget::USB);
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("NAND", ImVec2(106, 42))) {
                            enqueueTask(item->name, item->titleId, item->keyType, InstallTarget::NAND);
                        }
                        

                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }

                ImGui::EndTabItem();
            }

            // TAB 2: INSTALLED & UPDATES (WITH UPDATE ALL)
            if (ImGui::BeginTabItem("Installed & Updates")) {
                ImGui::Spacing();

                const auto& updates = updateMgr.getAvailableUpdates();
                bool hasUpdates = !updates.empty();



                

                // UPDATE ALL BUTTONS
                char updateUsbLabel[64];
                snprintf(updateUsbLabel, sizeof(updateUsbLabel), "Update All to USB (%u)", (unsigned int)updates.size());
                if (hasUpdates) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.15f, 0.55f, 0.25f, 1.0f));
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.20f, 0.68f, 0.32f, 1.0f));
                }
                if (ImGui::Button(updateUsbLabel, ImVec2(270, 44))) {
                    if (hasUpdates) {
                        startUpdateAllTasks(InstallTarget::USB);
                    }
                }
                if (hasUpdates) {
                    ImGui::PopStyleColor(2);
                }

                ImGui::SameLine();

                char updateNandLabel[64];
                snprintf(updateNandLabel, sizeof(updateNandLabel), "Update All to NAND (%u)", (unsigned int)updates.size());
                if (ImGui::Button(updateNandLabel, ImVec2(270, 44))) {
                    if (hasUpdates) {
                        startUpdateAllTasks(InstallTarget::NAND);
                    }
                }

                ImGui::SameLine();

                if (ImGui::Button("Rescan Titles", ImVec2(180, 44))) {
                    updateMgr.scanForUpdates();
                }

                

                ImGui::Separator();
                ImGui::Spacing();

                if (updates.empty()) {
                    ImGui::TextColored(ImVec4(0.25f, 1.0f, 0.4f, 1.0f), "All your installed games and titles are up to date!");
                } else {
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "Found %u available update(s):", (unsigned int)updates.size());
                    ImGui::Spacing();

                    ImVec2 listSize = ImVec2(-1, dispSize.y - 200);
                    if (ImGui::BeginTable("UpdatesTable", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, listSize)) {
                        ImGui::TableSetupColumn("Title", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 180);
                        ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, 260);
                        ImGui::TableHeadersRow();

                        for (size_t i = 0; i < updates.size(); ++i) {
                            const auto& up = updates[i];
                            ImGui::TableNextRow();

                            ImGui::TableSetColumnIndex(0);
                            ImGui::TextUnformatted(up.titleName.c_str());

                            ImGui::PushFont(fontSub);
                            char hexId[36];
                            snprintf(hexId, sizeof(hexId), "Update Title ID: %016llX", (unsigned long long)up.updateTitleId);
                            ImGui::TextColored(ImVec4(0.70f, 0.75f, 0.85f, 1.0f), "%s", hexId);
                            ImGui::PopFont();

                            ImGui::TableSetColumnIndex(1);
                            ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "[UPDATE AVAIL]");

                            ImGui::TableSetColumnIndex(2);
                            ImGui::PushID((int)i);

                            
                            if (ImGui::Button("USB", ImVec2(116, 42))) {
                                enqueueTask(up.titleName, up.updateTitleId, up.keyType, InstallTarget::USB);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("NAND", ImVec2(116, 42))) {
                                enqueueTask(up.titleName, up.updateTitleId, up.keyType, InstallTarget::NAND);
                            }
                            

                            ImGui::PopID();
                        }
                        ImGui::EndTable();
                    }
                }

                ImGui::EndTabItem();
            }

            // TAB 3: CUSTOM TITLE ID DOWNLOADER
            if (ImGui::BeginTabItem("Custom Title ID")) {
                ImGui::Spacing();
                ImGui::Text("Direct Download by Title ID (Custom Injects, GameCube, Homebrew)");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::SetNextItemWidth(420);
                ImGui::InputText("Title ID (Hex)", manualTitleIdBuf, IM_ARRAYSIZE(manualTitleIdBuf));

                ImGui::SetNextItemWidth(140);
                ImGui::InputText("Key Type (0-9)", manualKeyTypeBuf, IM_ARRAYSIZE(manualKeyTypeBuf));

                ImGui::Spacing();
                int targetInt = (defaultTarget == InstallTarget::USB) ? 1 : 0;
                ImGui::RadioButton("Install to NAND", &targetInt, 0); ImGui::SameLine();
                ImGui::RadioButton("Install to USB", &targetInt, 1);
                defaultTarget = (targetInt == 1) ? InstallTarget::USB : InstallTarget::NAND;

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();



                
                if (ImGui::Button("Download and Install Title", ImVec2(340, 50))) {
                    char* end = nullptr;
                    uint64_t tid = strtoull(manualTitleIdBuf, &end, 16);
                    uint8_t kt = (uint8_t)atoi(manualKeyTypeBuf);
                    if (tid != 0) {
                        char nameBuf[64];
                        snprintf(nameBuf, sizeof(nameBuf), "Custom Title 0x%016llX", (unsigned long long)tid);
                        enqueueTask(nameBuf, tid, kt, defaultTarget);
                    }
                }
                

                ImGui::EndTabItem();
            }

            // TAB 4: ACTIVE QUEUE
            if (ImGui::BeginTabItem("Active Queue")) {
                ImGui::Spacing();
                std::lock_guard<std::mutex> lock(g_queue.mtx);

                if (g_queue.state == ActiveTaskState::IDLE) {
                    ImGui::TextDisabled("No active download or installation in progress.");
                    ImGui::Spacing();
                    ImGui::Text("Select a title in 'Browse Titles' or 'Installed & Updates' to begin.");
                } else {
                    int taskTotal = (int)g_queue.tasks.size();
                    int taskCur = g_queue.currentTaskIndex + 1;
                    if (taskCur > taskTotal) taskCur = taskTotal;

                    if (taskTotal > 1) {
                        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "Batch Queue: Task %d of %d", taskCur, taskTotal);
                    }

                    ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "Target: %s", g_queue.currentTitleName.c_str());
                    char tidBuf[24];
                    snprintf(tidBuf, sizeof(tidBuf), "0x%016llX", (unsigned long long)g_queue.currentTitleId);
                    ImGui::TextDisabled("Title ID: %s | Destination: %s", tidBuf,
                                        (g_queue.currentTarget == InstallTarget::USB ? "USB Storage" : "NAND Memory"));
                    ImGui::Separator();
                    ImGui::Spacing();

                    ImGui::Text("Status: %s", g_queue.progress.statusMessage.c_str());

                    if (g_queue.state == ActiveTaskState::DOWNLOADING) {
                        float filePct = (g_queue.progress.fileTotalBytes > 0)
                            ? (float)g_queue.progress.fileCurrentBytes / (float)g_queue.progress.fileTotalBytes
                            : 0.0f;

                        float overallPct = (g_queue.progress.overallTotalBytes > 0)
                            ? (float)g_queue.progress.overallCurrentBytes / (float)g_queue.progress.overallTotalBytes
                            : 0.0f;

                        ImGui::Text("File [%d/%d]: %s",
                                    g_queue.progress.currentFileIndex,
                                    g_queue.progress.totalFiles,
                                    g_queue.progress.currentFileName.c_str());
                        ImGui::ProgressBar(filePct, ImVec2(-1, 0), "");

                        ImGui::Spacing();
                        char overallOverlay[64];
                        snprintf(overallOverlay, sizeof(overallOverlay), "%llu / %llu MB (%.2f MB/s)",
                                 (unsigned long long)(g_queue.progress.overallCurrentBytes / (1024 * 1024)),
                                 (unsigned long long)(g_queue.progress.overallTotalBytes / (1024 * 1024)),
                                 g_queue.progress.speedMBs);

                        ImGui::Text("Download Progress:");
                        ImGui::ProgressBar(overallPct, ImVec2(-1, 36), overallOverlay);

                        ImGui::Spacing();
                        if (ImGui::Button("Cancel Queue", ImVec2(240, 46))) {
                            cancelActiveQueue();
                        }
                    } else if (g_queue.state == ActiveTaskState::INSTALLING) {
                        float instPct = (float)g_queue.progress.installPercent / 100.0f;
                        char instOverlay[32];
                        snprintf(instOverlay, sizeof(instOverlay), "%u%%", g_queue.progress.installPercent);

                        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.2f, 1.0f), "Installing WUP package to storage... DO NOT POWER OFF CONSOLE.");
                        ImGui::ProgressBar(instPct, ImVec2(-1, 36), instOverlay);
                    } else if (g_queue.state == ActiveTaskState::COMPLETE) {
                        ImGui::TextColored(ImVec4(0.25f, 1.0f, 0.4f, 1.0f), "SUCCESS: %s", g_queue.progress.statusMessage.c_str());
                        if (ImGui::Button("Dismiss", ImVec2(180, 42))) {
                            g_queue.state = ActiveTaskState::IDLE;
                        }
                    } else if (g_queue.state == ActiveTaskState::ERROR_STATE) {
                        ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "ERROR: %s", g_queue.errorMessage.c_str());
                        if (ImGui::Button("Dismiss", ImVec2(180, 42))) {
                            g_queue.state = ActiveTaskState::IDLE;
                        }
                    }
                }

                ImGui::EndTabItem();
            }

            // TAB 5: SETTINGS & ABOUT
            if (ImGui::BeginTabItem("Settings & About")) {
                ImGui::Spacing();

                // Display WiiUDnldr branding logo
                if (logoTexture) {
                    ImGui::Image((ImTextureID)logoTexture, ImVec2((float)EMBEDDED_LOGO_WIDTH, (float)EMBEDDED_LOGO_HEIGHT));
                    ImGui::Spacing();
                }

                ImGui::TextColored(ImVec4(0.35f, 0.75f, 1.0f, 1.0f), "WiiUDnldr");
                ImGui::TextDisabled("Wii U Downloader & Title Manager | Main Coder: m3talun1t3d");
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::Text("Default Install Storage Target:");
                ImGui::SameLine();
                if (ImGui::RadioButton("USB Storage", defaultTarget == InstallTarget::USB)) {
                    defaultTarget = InstallTarget::USB;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton("NAND (System Memory)", defaultTarget == InstallTarget::NAND)) {
                    defaultTarget = InstallTarget::NAND;
                }

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::Text("GamePad / TV Interface Scaling:");
                static float currentScale = 1.0f;
                ImGui::SetNextItemWidth(300);
                if (ImGui::SliderFloat("Text & UI Scale", &currentScale, 0.8f, 1.4f, "%.2fx")) {
                    io.FontGlobalScale = currentScale;
                }
                ImGui::SameLine();
                if (ImGui::Button("Reset to 1.0x")) {
                    currentScale = 1.0f;
                    io.FontGlobalScale = 1.0f;
                }
                ImGui::TextDisabled("Use higher values for larger text, or lower values if content overflows.");

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                ImGui::Text("SD Staging Directory: %s", STAGING_LOCAL);
                ImGui::Text("Installer MCP Path:   %s", STAGING_MCP);

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::Text("Gamepad Navigation Controls:");
                ImGui::BulletText("D-Pad / Left Stick: Navigate UI elements");
                ImGui::BulletText("Button A: Select / Press Button");
                ImGui::BulletText("Button B: Go back / Cancel");
                ImGui::BulletText("Button X: Toggle USB vs NAND installation target");
                ImGui::BulletText("Button Y: Switch tabs");
                ImGui::BulletText("Button - (Minus): Exit to Wii U Menu");

                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }

        // Bottom Exit Bar
        ImGui::SetCursorPosY(dispSize.y - 48);
        ImGui::Separator();
        if (ImGui::Button("Exit to Wii U Menu (Minus)", ImVec2(280, 36))) {
            running = false;
        }

        ImGui::End();

        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 20, 22, 26, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), renderer);
        SDL_RenderPresent(renderer);
    }

    // Cancellation & cleanup on shutdown
    cancelActiveQueue();
    if (g_workerThreadActive) {
        OSJoinThread(&g_workerOSThread, nullptr);
        g_workerThreadActive = false;
    }

    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();

    for (auto gc : controllers) {
        if (gc) SDL_GameControllerClose(gc);
    }

    if (logoTexture) {
        SDL_DestroyTexture(logoTexture);
    }

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();

    curl_global_cleanup();
    socket_lib_finish();
    IMEnableAPD();
    WHBProcShutdown();
    return 0;
}
