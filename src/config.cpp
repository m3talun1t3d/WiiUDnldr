#include "config.hpp"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <sys/stat.h>
#include <unistd.h>

static std::string trim(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\r\n");
    return str.substr(first, (last - first + 1));
}

static bool parseIniFile(FILE* fp, AppConfig& config) {
    char lineBuf[256];
    bool foundAny = false;

    while (fgets(lineBuf, sizeof(lineBuf), fp)) {
        std::string line = trim(lineBuf);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.front() == '[' && line.back() == ']') continue;

        size_t eqPos = line.find('=');
        if (eqPos != std::string::npos) {
            std::string key = trim(line.substr(0, eqPos));
            std::string value = trim(line.substr(eqPos + 1));

            if (key == "server") { config.server = value; foundAny = true; }
            else if (key == "share") { config.share = value; foundAny = true; }
            else if (key == "user" || key == "username") { config.username = value; foundAny = true; }
            else if (key == "password") { config.password = value; foundAny = true; }
            else if (key == "workgroup") { config.workgroup = value; foundAny = true; }
            else if (key == "target") {
                std::string lowerVal = value;
                std::transform(lowerVal.begin(), lowerVal.end(), lowerVal.begin(), ::tolower);
                if (lowerVal == "usb") config.target = InstallTarget::USB;
                else config.target = InstallTarget::NAND;
                foundAny = true;
            }
        }
    }
    return foundAny;
}

AppConfig AppConfig::loadFromFile(const std::string& path) {
    AppConfig config;

    const char* paths[] = {
        path.c_str(),
        "fs:/vol/external01/wiiu/apps/wiiu_smb/config.ini",
        "sd:/wiiu/apps/wiiu_smb/config.ini",
        "fs:/vol/external01/config.ini",
        "sd:/config.ini"
    };

    for (const char* p : paths) {
        if (!p || strlen(p) == 0) continue;
        FILE* fp = fopen(p, "r");
        if (fp) {
            parseIniFile(fp, config);
            fclose(fp);
            return config;
        }
    }

    return config;
}

bool AppConfig::saveToFile(const std::string& path) const {
    const char* candidatePaths[] = {
        path.c_str(),
        "fs:/vol/external01/wiiu/apps/wiiu_smb/config.ini",
        "sd:/wiiu/apps/wiiu_smb/config.ini"
    };

    FILE* fp = nullptr;
    for (const char* p : candidatePaths) {
        if (!p || strlen(p) == 0) continue;
        fp = fopen(p, "w");
        if (!fp) {
            // Attempt to ensure parent folder exists
            std::string strPath = p;
            size_t slash = strPath.find_last_of('/');
            if (slash != std::string::npos) {
                std::string parent = strPath.substr(0, slash);
                mkdir(parent.c_str(), 0777);
            }
            fp = fopen(p, "w");
        }
        if (fp) break;
    }

    if (!fp) return false;

    fprintf(fp, "# Wii U SMB Installer Configuration\n\n");
    fprintf(fp, "[smb]\n");
    fprintf(fp, "server=%s\n", server.c_str());
    fprintf(fp, "share=%s\n", share.c_str());
    fprintf(fp, "user=%s\n", username.c_str());
    fprintf(fp, "password=%s\n", password.c_str());
    fprintf(fp, "workgroup=%s\n\n", workgroup.c_str());

    fprintf(fp, "[install]\n");
    fprintf(fp, "target=%s\n", (target == InstallTarget::USB ? "usb" : "nand"));

    fflush(fp);
    fclose(fp);
    return true;
}
