#pragma once

#include "Config.h"
#include <cstdint>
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
     * @brief Find a virtual server for a request.
     *
     * Matching is case-insensitive on the Host header and also requires the
     * request's local port and TLS state to match the vhost listener.
     * @param host The Host header value from the request (may include port)
     * @param port Local port the request was accepted on
     * @param secure Whether the connection uses TLS
     * @return Pointer to the matching config, or nullptr if not found
     */
    const VirtualServerConfig* findVirtualServer(const std::string& host,
                                                 uint16_t port,
                                                 bool secure) const;

    /**
     * @brief Find the first virtual server listening on the given port/TLS state.
     *
     * Used as a fallback when the Host header does not match any configured
     * domain. Returns nullptr when no vhost serves that listener.
     */
    const VirtualServerConfig* findDefaultVirtualServer(uint16_t port, bool secure) const;

    /**
     * @brief Resolve the port a virtual server listens on.
     *
     * An explicit [server] port wins. Otherwise HTTP vhosts use the global
     * port and HTTPS vhosts default to 443.
     */
    uint16_t getListenPort(const VirtualServerConfig& vhost) const;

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
     * @brief Normalize a Host header value for comparison.
     *
     * Trims whitespace, strips the port (including bracketed IPv6), lowercases
     * the result and removes a trailing FQDN dot.
     */
    static std::string normalizeHost(const std::string& host);

    /**
     * @brief Strip port number from a Host header value.
     * E.g., "example.com:8080" -> "example.com"
     */
    static std::string stripPort(const std::string& host);
};
