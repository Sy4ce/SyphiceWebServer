#include "ConfigManager.h"
#include "IniParser.h"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& value) {
    auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

} // namespace

void ConfigManager::loadGlobalConfig(const std::string& path) {
    auto cfg = IniParser::parse(path);

    m_globalConfig.port = IniParser::getInt(cfg, "global", "port", 8080);
    m_globalConfig.threads = IniParser::getInt(cfg, "global", "threads", 4);
    m_globalConfig.vhostsDir = IniParser::get(cfg, "global", "vhosts_dir", "sites");

    if (m_globalConfig.port < 1 || m_globalConfig.port > 65535) {
        throw std::runtime_error("Invalid 'port' in [global] section: " +
                                 std::to_string(m_globalConfig.port));
    }
    if (m_globalConfig.threads < 1) {
        throw std::runtime_error("Invalid 'threads' in [global] section: " +
                                 std::to_string(m_globalConfig.threads));
    }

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
    if (vhost.port < 0 || vhost.port > 65535) {
        throw std::runtime_error("Invalid 'port' in [server] section: " +
                                 std::to_string(vhost.port));
    }

    return vhost;
}

const VirtualServerConfig* ConfigManager::findVirtualServer(
    const std::string& host, uint16_t port, bool secure) const {
    const std::string domain = normalizeHost(host);
    if (domain.empty()) {
        return nullptr;
    }

    for (const auto& vhost : m_virtualServers) {
        if (normalizeHost(vhost.domain) == domain &&
            getListenPort(vhost) == port &&
            vhost.sslEnable == secure) {
            return &vhost;
        }
    }
    return nullptr;
}

const VirtualServerConfig* ConfigManager::findDefaultVirtualServer(
    uint16_t port, bool secure) const {
    for (const auto& vhost : m_virtualServers) {
        if (getListenPort(vhost) == port && vhost.sslEnable == secure) {
            return &vhost;
        }
    }
    return nullptr;
}

uint16_t ConfigManager::getListenPort(const VirtualServerConfig& vhost) const {
    if (vhost.port > 0) {
        return static_cast<uint16_t>(vhost.port);
    }
    if (vhost.sslEnable) {
        return 443;
    }
    return static_cast<uint16_t>(m_globalConfig.port);
}

std::string ConfigManager::normalizeHost(const std::string& host) {
    std::string normalized = stripPort(trim(host));
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    while (!normalized.empty() && normalized.back() == '.') {
        normalized.pop_back();
    }
    return normalized;
}

std::string ConfigManager::stripPort(const std::string& host) {
    if (!host.empty() && host.front() == '[') {
        const auto close = host.find(']');
        if (close != std::string::npos) {
            return host.substr(0, close + 1);
        }
    }

    const auto pos = host.find(':');
    if (pos != std::string::npos && host.find(':', pos + 1) == std::string::npos) {
        return host.substr(0, pos);
    }
    return host;
}
