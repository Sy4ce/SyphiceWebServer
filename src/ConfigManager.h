#pragma once

#include "Config.h"
#include <memory>
#include <optional>

/**
 * @brief Central configuration manager.
 *
 * Loads the global sws.ini and all virtual server .ini files from the
 * configured vhosts directory. Provides lookup methods to find the
 * matching virtual server for a given Host header.
 */
class ConfigManager {
public:
    ConfigManager() = default;
    ~ConfigManager() = default;

    /**
     * @brief Load the global configuration from sws.ini.
     * @param path Path to sws.ini
     * @throws std::runtime_error on parse failure
     */
    void loadGlobalConfig(const std::string& path);

    /**
     * @brief Load all virtual server .ini files from the vhosts directory.
     * @throws std::runtime_error if the vhosts directory cannot be read
     */
    void loadVirtualServers();

    /**
     * @brief Get the global configuration.
     */
    const GlobalConfig& getGlobalConfig() const { return m_globalConfig; }

    /**
     * @brief Find a virtual server config by its domain name.
     * @param host The Host header value from the request (may include port)
     * @return Pointer to the matching config, or nullptr if not found
     */
    const VirtualServerConfig* findVirtualServer(const std::string& host) const;

    /**
     * @brief Get all loaded virtual server configs.
     */
    const std::vector<VirtualServerConfig>& getVirtualServers() const {
        return m_virtualServers;
    }

private:
    GlobalConfig m_globalConfig;
    std::vector<VirtualServerConfig> m_virtualServers;

    /**
     * @brief Parse a single virtual server .ini file.
     */
    VirtualServerConfig parseVirtualServerConfig(const std::string& filepath) const;

    /**
     * @brief Strip port number from a Host header value.
     * E.g., "example.com:8080" -> "example.com"
     */
    static std::string stripPort(const std::string& host);
};
