#pragma once

#include <string>
#include <map>
#include <vector>
#include <filesystem>

namespace fs = std::filesystem;

/**
 * @brief Global server configuration parsed from sws.ini.
 */
struct GlobalConfig {
    int port = 8080;
    int threads = 4;
    std::string vhostsDir = "sites";
};

/**
 * @brief Configuration for a single virtual server (virtual host).
 *
 * Each virtual server is defined in a separate .ini file under the vhosts
 * directory. It binds a domain name to a document root directory.
 */
struct VirtualServerConfig {
    std::string domain;          ///< Server name / domain (e.g., example.com)
    std::string root;            ///< Document root directory for this vhost
    int port = 0;                ///< Override port; 0 means use global port
    bool sslEnable = false;      ///< Whether SSL is enabled for this vhost
    std::string sslCertFile;     ///< SSL certificate file path
    std::string sslKeyFile;      ///< SSL private key file path
};

/**
 * @brief Per-file endpoint configuration parsed from a .swscf file.
 *
 * When a file at path /a/b/c.html has a corresponding .swscf file
 * at <root>/a/b/c.html.swscf, this configuration is applied to the
 * response (e.g., cache-control headers, custom content types).
 */
struct FileEndpointConfig {
    int cacheMaxAge = 0;                       ///< Cache-Control max-age in seconds
    std::string contentType;                   ///< Override Content-Type
    std::map<std::string, std::string> extraHeaders; ///< Additional response headers
};

/**
 * @brief Proxy/forward endpoint configuration parsed from a .swstg file.
 *
 * When a path like /api/upload needs to be forwarded to a backend,
 * a .swstg file at <root>/api/upload.swstg defines the target and timeout.
 */
struct ProxyEndpointConfig {
    std::string target;   ///< Backend target URL (e.g., http://127.0.0.1:3000)
    int timeout = 30;     ///< Request timeout in seconds
};
