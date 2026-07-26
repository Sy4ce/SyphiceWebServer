#include <drogon/drogon.h>
#include "ConfigManager.h"
#include "IniParser.h"
#include "Version.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;
using namespace drogon;

// ============================================================================
// Configuration file extensions
// ============================================================================
constexpr const char* FILE_CONFIG_EXT = ".swscf";   ///< Extension for per-file endpoint config
constexpr const char* PROXY_CONFIG_EXT = ".swstg";   ///< Extension for proxy/forward endpoint config

// ============================================================================
// Forward declarations
// ============================================================================
static void handleRequest(const ConfigManager& configMgr,
                          const HttpRequestPtr& req,
                          std::function<void(const HttpResponsePtr&)>&& callback);

static void serveFile(const std::string& filePath,
                      const FileEndpointConfig* fileCfg,
                      std::function<void(const HttpResponsePtr&)>&& callback);

static void proxyRequest(const std::string& target,
                         int timeout,
                         const HttpRequestPtr& req,
                         std::function<void(const HttpResponsePtr&)>&& callback);

static std::optional<FileEndpointConfig> loadFileConfig(const fs::path& swscfPath);

static std::optional<ProxyEndpointConfig> loadProxyConfig(const fs::path& swstgPath);

static std::string getMimeType(const std::string& path);

// ============================================================================
// Entry point
// ============================================================================
int main(int argc, char* argv[]) {
    // Determine config file path
    std::string configPath = "sws.ini";
    if (argc > 1) {
        configPath = argv[1];
    }

    std::cout << "=== Syphice Web Server (SWS) v" << SWS_VERSION_STRING << " ===" << std::endl;

    // Load configuration
    ConfigManager configMgr;
    try {
        configMgr.loadGlobalConfig(configPath);
        configMgr.loadVirtualServers();
    } catch (const std::exception& e) {
        std::cerr << "Fatal: " << e.what() << std::endl;
        return 1;
    }

    const auto& globalCfg = configMgr.getGlobalConfig();

    // Configure Drogon
    auto& app = drogon::app();

    app.setThreadNum(globalCfg.threads);

    // Disable Drogon's built-in config file loading
    // We manage all configuration ourselves via sws.ini

    // Register a catch-all request handler using a regex pattern.
    // This matches every incoming path and routes through our custom logic.
    auto handler = [&configMgr](const HttpRequestPtr& req,
                                std::function<void(const HttpResponsePtr&)>&& callback) {
        handleRequest(configMgr, req, std::move(callback));
    };

    app.registerHandlerViaRegex(
        ".*",
        handler,
        {Get, Post, Put, Delete, Options, Patch, Head});

    // Set up listeners
    app.addListener("0.0.0.0", globalCfg.port);

    std::cout << "[Server] Listening on 0.0.0.0:" << globalCfg.port << std::endl;
    std::cout << "[Server] Virtual hosts: " << configMgr.getVirtualServers().size() << std::endl;

    // Run the server
    app.run();

    return 0;
}

// ============================================================================
// Request routing
// ============================================================================

/**
 * @brief Main request handler: resolves the virtual server, checks for proxy
 *        or file config, and serves the response.
 */
static void handleRequest(const ConfigManager& configMgr,
                          const HttpRequestPtr& req,
                          std::function<void(const HttpResponsePtr&)>&& callback) {
    // Determine the virtual server from the Host header
    std::string host = req->getHeader("Host");
    const VirtualServerConfig* vhost = nullptr;

    if (!host.empty()) {
        vhost = configMgr.findVirtualServer(host);
    }

    // If no virtual server matched, try the first one as default
    if (vhost == nullptr) {
        const auto& servers = configMgr.getVirtualServers();
        if (!servers.empty()) {
            vhost = &servers.front();
            std::cout << "[Request] No matching vhost for '" << host
                      << "', using default: " << vhost->domain << std::endl;
        }
    }

    if (vhost == nullptr) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k503ServiceUnavailable);
        resp->setBody("No virtual server configured for this host.");
        callback(resp);
        return;
    }

    // Get the request path
    std::string reqPath = req->path();

    // Sanitize the path to prevent directory traversal
    // Remove leading slash for filesystem operations
    if (!reqPath.empty() && reqPath[0] == '/') {
        reqPath = reqPath.substr(1);
    }
    if (reqPath.empty()) {
        reqPath = "index.html";
    }

    // Build the full filesystem path
    fs::path rootPath = fs::absolute(vhost->root);
    fs::path fullPath = rootPath / reqPath;

    // Normalize to prevent directory traversal attacks
    fs::path normalizedPath = fullPath.lexically_normal();
    // Ensure the normalized path is within the root directory
    std::string rootStr = rootPath.string();
    std::string normStr = normalizedPath.string();
    if (normStr.find(rootStr) != 0) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k403Forbidden);
        resp->setBody("Forbidden: path traversal detected.");
        callback(resp);
        return;
    }

    // ---- Priority 1: Check for proxy/forward config (.swstg) ----
    fs::path proxyConfigPath(rootStr + "/" + reqPath + PROXY_CONFIG_EXT);
    // Normalize the proxy config path too
    proxyConfigPath = proxyConfigPath.lexically_normal();
    if (fs::exists(proxyConfigPath) && fs::is_regular_file(proxyConfigPath)) {
        std::cout << "[Request] Proxy config found: " << proxyConfigPath << std::endl;
        auto proxyCfg = loadProxyConfig(proxyConfigPath);
        if (proxyCfg.has_value()) {
            // Append the remaining path to the target if the request path
            // is deeper than the proxy config path.
            // e.g., .swstg at /api/upload, request is /api/upload/image ->
            //       forward to <target>/image
            proxyRequest(proxyCfg->target, proxyCfg->timeout, req, std::move(callback));
            return;
        }
    }

    // ---- Priority 2: Serve the actual file ----
    if (fs::exists(normalizedPath) && fs::is_regular_file(normalizedPath)) {
        // Check for per-file config (.swscf)
        fs::path fileConfigPath(normalizedPath.string() + FILE_CONFIG_EXT);
        const FileEndpointConfig* fileCfgPtr = nullptr;
        std::optional<FileEndpointConfig> fileCfg;

        if (fs::exists(fileConfigPath) && fs::is_regular_file(fileConfigPath)) {
            fileCfg = loadFileConfig(fileConfigPath);
            if (fileCfg.has_value()) {
                fileCfgPtr = &(*fileCfg);
            }
        }

        serveFile(normalizedPath.string(), fileCfgPtr, std::move(callback));
        return;
    }

    // ---- Priority 3: Try adding .html extension (clean URLs) ----
    fs::path htmlPath(normalizedPath.string() + ".html");
    if (fs::exists(htmlPath) && fs::is_regular_file(htmlPath)) {
        serveFile(htmlPath.string(), nullptr, std::move(callback));
        return;
    }

    // ---- Priority 4: Try directory index ----
    if (fs::exists(normalizedPath) && fs::is_directory(normalizedPath)) {
        fs::path indexPath = normalizedPath / "index.html";
        if (fs::exists(indexPath) && fs::is_regular_file(indexPath)) {
            serveFile(indexPath.string(), nullptr, std::move(callback));
            return;
        }
    }

    // ---- 404 Not Found ----
    auto resp = HttpResponse::newHttpResponse();
    resp->setStatusCode(k404NotFound);
    resp->setBody("404 Not Found: " + req->path());
    callback(resp);
}

// ============================================================================
// File serving
// ============================================================================

/**
 * @brief Serve a static file with optional per-file configuration.
 */
static void serveFile(const std::string& filePath,
                      const FileEndpointConfig* fileCfg,
                      std::function<void(const HttpResponsePtr&)>&& callback) {
    auto resp = HttpResponse::newFileResponse(filePath);

    if (resp->statusCode() == k200OK) {
        // Apply per-file configuration if available
        if (fileCfg != nullptr) {
            if (!fileCfg->contentType.empty()) {
                resp->setContentTypeString(fileCfg->contentType);
            }
            if (fileCfg->cacheMaxAge > 0) {
                resp->addHeader("Cache-Control",
                                "public, max-age=" + std::to_string(fileCfg->cacheMaxAge));
            }
            for (const auto& [key, value] : fileCfg->extraHeaders) {
                resp->addHeader(key, value);
            }
        } else {
            // Default: set MIME type based on extension
            std::string mime = getMimeType(filePath);
            if (!mime.empty()) {
                resp->setContentTypeString(mime);
            }
        }
    }

    std::cout << "[File] " << filePath << " -> " << resp->statusCode() << std::endl;
    callback(resp);
}

// ============================================================================
// Proxy / forwarding
// ============================================================================

/**
 * @brief Forward a request to a backend target using Drogon's HTTP client.
 */
static void proxyRequest(const std::string& target,
                         int timeout,
                         const HttpRequestPtr& req,
                         std::function<void(const HttpResponsePtr&)>&& callback) {
    // Create an HTTP client for the target with the configured timeout
    auto client = HttpClient::newHttpClient(target, false, static_cast<double>(timeout));

    // Build the proxy request
    auto proxyReq = HttpRequest::newHttpRequest();
    proxyReq->setMethod(req->getMethod());
    proxyReq->setPath(req->path());
    proxyReq->setBody(std::string(req->getBody()));

    // Copy query parameters
    for (const auto& [key, value] : req->getParameters()) {
        proxyReq->setParameter(key, value);
    }

    // Copy relevant headers
    for (const auto& [key, value] : req->getHeaders()) {
        // Skip hop-by-hop headers
        if (key == "Host" || key == "Connection" || key == "Transfer-Encoding" ||
            key == "Keep-Alive" || key == "Proxy-Authorization" ||
            key == "TE" || key == "Trailer" || key == "Upgrade") {
            continue;
        }
        proxyReq->addHeader(key, value);
    }

    std::cout << "[Proxy] Forwarding " << req->getMethodString()
              << " " << req->path() << " -> " << target << std::endl;

    // Send the request and pipe the response back
    client->sendRequest(proxyReq,
        [callback = std::move(callback), target](
            ReqResult result, const HttpResponsePtr& resp) {
            if (result == ReqResult::Ok && resp != nullptr) {
                callback(resp);
            } else {
                auto errResp = HttpResponse::newHttpResponse();
                errResp->setStatusCode(k502BadGateway);
                std::string reason;
                switch (result) {
                    case ReqResult::Timeout: reason = "Timeout"; break;
                    case ReqResult::NetworkFailure: reason = "Network failure"; break;
                    case ReqResult::BadServerAddress: reason = "Bad server address"; break;
                    default: reason = "Unknown error"; break;
                }
                errResp->setBody("502 Bad Gateway: Proxy to " + target + " failed (" + reason + ")");
                callback(errResp);
            }
        });
}

// ============================================================================
// Config file loaders (.swscf / .swstg)
// ============================================================================

/**
 * @brief Load a per-file endpoint configuration from a .swscf file.
 */
static std::optional<FileEndpointConfig> loadFileConfig(const fs::path& swscfPath) {
    try {
        auto cfg = IniParser::parse(swscfPath.string());
        FileEndpointConfig fileCfg;

        fileCfg.cacheMaxAge = IniParser::getInt(cfg, "cache", "max_age", 0);
        fileCfg.contentType = IniParser::get(cfg, "file", "content_type");

        // Load extra headers from the [headers] section
        auto secIt = cfg.find("headers");
        if (secIt != cfg.end()) {
            fileCfg.extraHeaders = secIt->second;
        }

        return fileCfg;
    } catch (const std::exception& e) {
        std::cerr << "[Config] Error loading " << swscfPath << ": " << e.what() << std::endl;
        return std::nullopt;
    }
}

/**
 * @brief Load a proxy endpoint configuration from a .swstg file.
 */
static std::optional<ProxyEndpointConfig> loadProxyConfig(const fs::path& swstgPath) {
    try {
        auto cfg = IniParser::parse(swstgPath.string());
        ProxyEndpointConfig proxyCfg;

        proxyCfg.target = IniParser::get(cfg, "proxy", "target");
        proxyCfg.timeout = IniParser::getInt(cfg, "proxy", "timeout", 30);

        if (proxyCfg.target.empty()) {
            std::cerr << "[Config] Missing 'target' in " << swstgPath << std::endl;
            return std::nullopt;
        }

        return proxyCfg;
    } catch (const std::exception& e) {
        std::cerr << "[Config] Error loading " << swstgPath << ": " << e.what() << std::endl;
        return std::nullopt;
    }
}

// ============================================================================
// MIME type helper
// ============================================================================

/**
 * @brief Simple MIME type detection based on file extension.
 */
static std::string getMimeType(const std::string& path) {
    static const std::map<std::string, std::string> mimeMap = {
        {".html",   "text/html; charset=utf-8"},
        {".htm",    "text/html; charset=utf-8"},
        {".css",    "text/css; charset=utf-8"},
        {".js",     "application/javascript; charset=utf-8"},
        {".json",   "application/json; charset=utf-8"},
        {".xml",    "application/xml; charset=utf-8"},
        {".txt",    "text/plain; charset=utf-8"},
        {".md",     "text/markdown; charset=utf-8"},
        {".png",    "image/png"},
        {".jpg",    "image/jpeg"},
        {".jpeg",   "image/jpeg"},
        {".gif",    "image/gif"},
        {".svg",    "image/svg+xml"},
        {".ico",    "image/x-icon"},
        {".webp",   "image/webp"},
        {".mp4",    "video/mp4"},
        {".webm",   "video/webm"},
        {".mp3",    "audio/mpeg"},
        {".wav",    "audio/wav"},
        {".ogg",    "audio/ogg"},
        {".pdf",    "application/pdf"},
        {".zip",    "application/zip"},
        {".tar",    "application/x-tar"},
        {".gz",     "application/gzip"},
        {".woff",   "font/woff"},
        {".woff2",  "font/woff2"},
        {".ttf",    "font/ttf"},
        {".eot",    "application/vnd.ms-fontobject"},
    };

    auto pos = path.rfind('.');
    if (pos != std::string::npos) {
        std::string ext = path.substr(pos);
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        auto it = mimeMap.find(ext);
        if (it != mimeMap.end()) {
            return it->second;
        }
    }
    return "application/octet-stream";
}
