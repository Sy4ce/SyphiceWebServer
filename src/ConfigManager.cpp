#include "ConfigManager.h"
#include "IniParser.h"
#include <iostream>
#include <algorithm>

namespace fs = std::filesystem;

void ConfigManager::loadGlobalConfig(const std::string& path) {
    auto cfg = IniParser::parse(path);

    m_globalConfig.port = IniParser::getInt(cfg, "global", "port", 8080);
    m_globalConfig.threads = IniParser::getInt(cfg, "global", "threads", 4);
    m_globalConfig.vhostsDir = IniParser::get(cfg, "global", "vhosts_dir", "sites");

    std::cout << "[Config] Global config loaded: port=" << m_globalConfig.port
              << ", threads=" << m_globalConfig.threads
              << ", vhosts_dir=" << m_globalConfig.vhostsDir << std::endl;
}

void ConfigManager::loadVirtualServers() {
    fs::path vhostsPath(m_globalConfig.vhostsDir);

    if (!fs::exists(vhostsPath) || !fs::is_directory(vhostsPath)) {
        std::cerr << "[Config] Warning: vhosts directory '" << vhostsPath
                  << "' does not exist or is not a directory." << std::endl;
        return;
    }

    for (const auto& entry : fs::directory_iterator(vhostsPath)) {
        if (!entry.is_regular_file()) continue;

        auto ext = entry.path().extension().string();
        if (ext != ".ini") continue;

        try {
            auto vhost = parseVirtualServerConfig(entry.path().string());
            std::cout << "[Config] Loaded virtual server: " << vhost.domain
                      << " -> " << vhost.root << std::endl;
            m_virtualServers.push_back(std::move(vhost));
        } catch (const std::exception& e) {
            std::cerr << "[Config] Error parsing " << entry.path()
                      << ": " << e.what() << std::endl;
        }
    }

    std::cout << "[Config] Total virtual servers loaded: "
              << m_virtualServers.size() << std::endl;
}

VirtualServerConfig ConfigManager::parseVirtualServerConfig(
    const std::string& filepath) const {
    auto cfg = IniParser::parse(filepath);

    VirtualServerConfig vhost;
    vhost.domain = IniParser::get(cfg, "server", "domain");
    vhost.root = IniParser::get(cfg, "server", "root");
    vhost.port = IniParser::getInt(cfg, "server", "port", 0);
    vhost.sslEnable = IniParser::getBool(cfg, "ssl", "enable", false);
    vhost.sslCertFile = IniParser::get(cfg, "ssl", "cert_file");
    vhost.sslKeyFile = IniParser::get(cfg, "ssl", "key_file");

    if (vhost.domain.empty()) {
        throw std::runtime_error("Missing 'domain' in [server] section");
    }
    if (vhost.root.empty()) {
        throw std::runtime_error("Missing 'root' in [server] section");
    }

    return vhost;
}

const VirtualServerConfig* ConfigManager::findVirtualServer(
    const std::string& host) const {
    std::string domain = stripPort(host);

    for (const auto& vhost : m_virtualServers) {
        if (vhost.domain == domain) {
            return &vhost;
        }
    }
    return nullptr;
}

std::string ConfigManager::stripPort(const std::string& host) {
    auto pos = host.find(':');
    if (pos != std::string::npos) {
        return host.substr(0, pos);
    }
    return host;
}
