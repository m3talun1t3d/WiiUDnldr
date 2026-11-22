#pragma once

#include <string>

enum class InstallTarget {
    NAND = 0,
    USB = 1
};

struct AppConfig {
    std::string server = "192.168.1.100";
    std::string share = "WiiU";
    std::string username = "guest";
    std::string password = "";
    std::string workgroup = "WORKGROUP";
    InstallTarget target = InstallTarget::NAND;

    static AppConfig loadFromFile(const std::string& path);
    bool saveToFile(const std::string& path) const;
};
