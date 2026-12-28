#include <drogon/drogon.h>
#include "ConfigManager.h"
#include "IniParser.h"
#include "PathUtils.h"
#include "ProxyUtils.h"
#include "Version.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace drogon;

// ============================================================================
// Configuration file extensions
// ============================================================================
constexpr const char* FILE_CONFIG_EXT = ".swscf";   ///< Extension for per-file endpoint config
constexpr const char* PROXY_CONFIG_EXT = ".swstg";  ///< Extension for proxy/forward endpoint config

// ============================================================================
// Forward declarations
// ============================================================================
static void handleRequest(const ConfigManager& configMgr,
                          const HttpRequestPtr& req,
                          std::function<void(const HttpResponsePtr&)>&& callback);

static void serveFile(const std::string& filePath,
                      const FileEndpointConfig* fileCfg,
                      std::function<void(const HttpResponsePtr&)>&& callback);

static void serveFileWithConfig(const fs::path& filePath,
                                std::function<void(const HttpResponsePtr&)>&& callback);
static void proxyRequest(const sws::UpstreamTarget& target,
                         const ProxyEndpointConfig& proxyCfg,
                         const std::string& upstreamPath,
                         const HttpRequestPtr& req,
                         std::function<void(const HttpResponsePtr&)>&& callback);

static std::optional<FileEndpointConfig> loadFileConfig(const fs::path& swscfPath);

static std::optional<ProxyEndpointConfig> loadProxyConfig(const fs::path& swstgPath);

static std::string getMimeType(const std::string& path);

// ============================================================================
// Listener setup
// ============================================================================

namespace {

struct ListenerSpec {
    bool useTls = false;
    std::string certFile;
    std::string keyFile;
};

/**
 * @brief Open one listener per (port, TLS) pair required by the configuration.
 *
 * The global port is always served over plain HTTP. Virtual servers can add
 * listeners on other ports and/or HTTPS listeners with their own certificate.
 * Drogon cannot serve two different certificates on the same port, so that
 * configuration is rejected with a clear error.
 */
bool setupListeners(HttpAppFramework& app,
                    const ConfigManager& configMgr,
                    const GlobalConfig& globalCfg) {
    if (globalCfg.port < 1 || globalCfg.port > 65535) {
        std::cerr << "[Config] Fatal: invalid global port " << globalCfg.port << std::endl;
        return false;
    }

    std::map<uint16_t, ListenerSpec> listeners;

    auto addListener = [&](uint16_t port, const ListenerSpec& spec) -> bool {
        auto [it, inserted] = listeners.emplace(port, spec);
        if (inserted) {
            return true;
        }
        if (it->second.useTls != spec.useTls) {
            std::cerr << "[Config] Fatal: port " << port
                      << " is configured for both HTTP and HTTPS." << std::endl;
            return false;
        }
        if (spec.useTls &&
            (it->second.certFile != spec.certFile || it->second.keyFile != spec.keyFile)) {
            std::cerr << "[Config] Fatal: port " << port
                      << " is used by multiple HTTPS virtual servers with different "
                         "certificates. One certificate per port is supported."
                      << std::endl;
            return false;
        }
        return true;
    };

    // Plain HTTP on the global port is always available.
    if (!addListener(static_cast<uint16_t>(globalCfg.port), ListenerSpec{})) {
        return false;
    }

    for (const auto& vhost : configMgr.getVirtualServers()) {
        const uint16_t port = configMgr.getListenPort(vhost);
        ListenerSpec spec;
        spec.useTls = vhost.sslEnable;

        if (vhost.sslEnable) {
            if (vhost.sslCertFile.empty() || vhost.sslKeyFile.empty()) {
                std::cerr << "[Config] Fatal: virtual server '" << vhost.domain
                          << "' enables SSL but cert_file/key_file is missing." << std::endl;
                return false;
            }
            std::error_code ec;
            if (!fs::is_regular_file(vhost.sslCertFile, ec)) {
                std::cerr << "[Config] Fatal: SSL certificate for '" << vhost.domain
                          << "' not found: " << vhost.sslCertFile << std::endl;
                return false;
            }
            if (!fs::is_regular_file(vhost.sslKeyFile, ec)) {
                std::cerr << "[Config] Fatal: SSL private key for '" << vhost.domain
                          << "' not found: " << vhost.sslKeyFile << std::endl;
                return false;
            }
            spec.certFile = vhost.sslCertFile;
            spec.keyFile = vhost.sslKeyFile;
        }

        if (!addListener(port, spec)) {
            return false;
        }
    }

    for (const auto& [port, spec] : listeners) {
        if (spec.useTls) {
            app.addListener("0.0.0.0", port, true, spec.certFile, spec.keyFile);
            std::cout << "[Server] Listening on https://0.0.0.0:" << port << std::endl;
        } else {
            app.addListener("0.0.0.0", port);
            std::cout << "[Server] Listening on http://0.0.0.0:" << port << std::endl;
        }
    }
    return true;
}

bool hasReservedConfigExtension(const std::string& relativePath) {
    const std::string ext = sws::toLowerCopy(fs::path(relativePath).extension().string());
    return ext == FILE_CONFIG_EXT || ext == PROXY_CONFIG_EXT;
}

} // namespace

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

    if (!setupListeners(app, configMgr, globalCfg)) {
        return 1;
    }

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
    // Determine the virtual server from the Host header, local port and TLS state
    const std::string host = req->getHeader("Host");
    const uint16_t localPort = req->getLocalAddr().toPort();
    const bool secure = req->isOnSecureConnection();

    const VirtualServerConfig* vhost = nullptr;
    if (!host.empty()) {
        vhost = configMgr.findVirtualServer(host, localPort, secure);
    }

    // If no virtual server matched, fall back to the first one listening here
    if (vhost == nullptr) {
        vhost = configMgr.findDefaultVirtualServer(localPort, secure);
        if (vhost != nullptr) {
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

    // Get the request path (already URL-decoded by Drogon) and make it relative
    std::string reqPath = req->path();
    const auto firstNonSlash = reqPath.find_first_not_of('/');
    if (firstNonSlash == std::string::npos) {
        reqPath = "index.html";
    } else {
        reqPath = reqPath.substr(firstNonSlash);
    }

    // Resolve and normalize the path inside the document root.
    sws::ResolvedPath resolved;
    const auto resolveResult =
        sws::resolvePathWithinRoot(fs::path(vhost->root), reqPath, resolved);
    if (resolveResult == sws::PathResolveResult::Forbidden) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k403Forbidden);
        resp->setBody("Forbidden: path traversal detected.");
        callback(resp);
        return;
    }
    if (resolveResult == sws::PathResolveResult::Invalid) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k400BadRequest);
        resp->setBody("Bad Request: invalid path.");
        callback(resp);
        return;
    }

    // Never expose or proxy the endpoint configuration files themselves.
    if (hasReservedConfigExtension(resolved.relative)) {
        auto resp = HttpResponse::newHttpResponse();
        resp->setStatusCode(k404NotFound);
        resp->setBody("404 Not Found: " + req->path());
        callback(resp);
        return;
    }

    // ---- Priority 1: Check for proxy/forward config (.swstg) ----
    // The deepest .swstg along the request path wins, so a config at
    // /api/upload applies to /api/upload and every request below it. A target
    // without a path preserves the original path; a target with a path
    // replaces the matched prefix with it (nginx proxy_pass semantics).
    if (auto route = sws::findProxyRoute(fs::path(vhost->root), resolved.relative)) {
        std::cout << "[Request] Proxy config found: " << route->configPath << std::endl;
        auto proxyCfg = loadProxyConfig(route->configPath);
        if (!proxyCfg.has_value()) {
            auto resp = HttpResponse::newHttpResponse();
            resp->setStatusCode(k500InternalServerError);
            resp->setBody("500 Internal Server Error: invalid proxy configuration.");
            callback(resp);
            return;
        }

        auto target = sws::parseUpstreamTarget(proxyCfg->target);
        if (!target.has_value()) {
            std::cerr << "[Proxy] Invalid target in " << route->configPath << ": "
                      << proxyCfg->target << std::endl;
            auto resp = HttpResponse::newHttpResponse();
            resp->setStatusCode(k500InternalServerError);
            resp->setBody("500 Internal Server Error: invalid proxy target.");
            callback(resp);
            return;
        }

        const std::string upstreamPath =
            sws::buildUpstreamPath(*target, resolved.relative, route->remainder);
        proxyRequest(*target, *proxyCfg, upstreamPath, req, std::move(callback));
        return;
    }

    // ---- Priority 2: Serve the actual file ----
    std::error_code ec;
    if (fs::is_regular_file(resolved.absolute, ec)) {
        serveFileWithConfig(resolved.absolute, std::move(callback));
        return;
    }

    // ---- Priority 3: Try adding .html extension (clean URLs) ----
    const fs::path htmlPath(resolved.absolute.string() + ".html");
    if (fs::is_regular_file(htmlPath, ec)) {
        serveFileWithConfig(htmlPath, std::move(callback));
        return;
    }

    // ---- Priority 4: Try directory index ----
    if (fs::is_directory(resolved.absolute, ec)) {
        const fs::path indexPath = resolved.absolute / "index.html";
        if (fs::is_regular_file(indexPath, ec)) {
            serveFileWithConfig(indexPath, std::move(callback));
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
        // Apply an explicit content type, otherwise detect it from the extension.
        std::string mime;
        if (fileCfg != nullptr && !fileCfg->contentType.empty()) {
            mime = fileCfg->contentType;
        } else {
            mime = getMimeType(filePath);
        }
        if (!mime.empty()) {
            resp->setContentTypeString(mime);
        }

        if (fileCfg != nullptr) {
            if (fileCfg->cacheMaxAge > 0) {
                resp->addHeader("Cache-Control",
                                "public, max-age=" + std::to_string(fileCfg->cacheMaxAge));
            }
            for (const auto& [key, value] : fileCfg->extraHeaders) {
                resp->addHeader(key, value);
            }
        }
    }

    std::cout << "[File] " << filePath << " -> " << resp->statusCode() << std::endl;
    callback(resp);
}

/**
 * @brief Serve a file, loading its sibling .swscf configuration if present.
 *
 * This is used for direct hits, clean-URL .html resolution and directory
 * indexes alike, so endpoint config applies no matter how a file was resolved.
 */
static void serveFileWithConfig(const fs::path& filePath,
                                std::function<void(const HttpResponsePtr&)>&& callback) {
    std::optional<FileEndpointConfig> fileCfg;
    const fs::path configPath(filePath.string() + FILE_CONFIG_EXT);

    std::error_code ec;
    if (fs::is_regular_file(configPath, ec)) {
        fileCfg = loadFileConfig(configPath);
    }

    serveFile(filePath.string(), fileCfg.has_value() ? &(*fileCfg) : nullptr,
              std::move(callback));
}

// ============================================================================
// Proxy / forwarding
// ============================================================================

static bool isHopByHopHeader(const std::string& lowerName) {
    return lowerName == "connection" || lowerName == "keep-alive" ||
           lowerName == "proxy-authenticate" || lowerName == "proxy-authorization" ||
           lowerName == "te" || lowerName == "trailer" ||
           lowerName == "transfer-encoding" || lowerName == "upgrade";
}

/**
 * @brief Forward a request to a backend target using Drogon's HTTP client.
 *
 * Method, decoded path (rewritten to the upstream path), raw query string,
 * headers (except hop-by-hop headers) and body are preserved. The request
 * object is reused in pass-through mode, which keeps the raw query string
 * intact and avoids the framework inventing extra headers.
 */
static void proxyRequest(const sws::UpstreamTarget& target,
                         const ProxyEndpointConfig& proxyCfg,
                         const std::string& upstreamPath,
                         const HttpRequestPtr& req,
                         std::function<void(const HttpResponsePtr&)>&& callback) {
    // newHttpClient(hostString) requires scheme://authority; the timeout is
    // passed to sendRequest() instead (the old overload was called wrongly).
    auto client = HttpClient::newHttpClient(target.origin, nullptr, false, true);
    if (!client) {
        auto errResp = HttpResponse::newHttpResponse();
        errResp->setStatusCode(k502BadGateway);
        errResp->setBody("502 Bad Gateway: could not create HTTP client for " +
                         target.origin);
        callback(errResp);
        return;
    }

    // Strip hop-by-hop headers plus headers that must be regenerated.
    std::vector<std::string> removeHeaders;
    for (const auto& [key, value] : req->getHeaders()) {
        static_cast<void>(value);
        const std::string lowerKey = sws::toLowerCopy(key);
        if (isHopByHopHeader(lowerKey) || lowerKey == "host" ||
            lowerKey == "content-length" || lowerKey == "expect") {
            removeHeaders.push_back(key);
        }
    }
    for (const auto& key : removeHeaders) {
        req->removeHeader(key);
    }

    const HttpMethod method = req->getMethod();
    const bool bodyAllowed = method == Post || method == Put || method == Patch ||
                             method == Options || method == Delete;
    if (bodyAllowed || req->bodyLength() > 0) {
        req->addHeader("content-length", std::to_string(req->bodyLength()));
    }

    // Rewrite the path (already percent-encoded by encodePath where needed),
    // keep the raw query string, and let HttpClient add the upstream Host.
    req->setPath(upstreamPath);
    req->setPathEncode(false);
    req->setPassThrough(true);

    std::cout << "[Proxy] Forwarding " << req->getMethodString() << " "
              << upstreamPath << " -> " << target.origin << std::endl;

    const double timeout = static_cast<double>(proxyCfg.timeout);
    client->sendRequest(
        req,
        [callback = std::move(callback), origin = target.origin](
            ReqResult result, const HttpResponsePtr& resp) {
            if (result == ReqResult::Ok && resp != nullptr) {
                // Drogon writes the Content-Type field itself when
                // contentTypeString_ is set, but the parsed upstream response
                // also keeps "content-type" in its header map. Capture it, drop
                // the copies and restore it once to avoid duplicate headers.
                const std::string contentType = resp->getHeader("content-type");

                // Let Drogon regenerate Content-Length/Date/Server and drop
                // connection-level headers from the upstream response.
                static const char* const kRegeneratedOrHopByHop[] = {
                    "content-type", "content-length", "transfer-encoding", "connection",
                    "keep-alive", "proxy-authenticate", "proxy-authorization", "te",
                    "trailer", "upgrade", "date", "server"};
                for (const char* header : kRegeneratedOrHopByHop) {
                    resp->removeHeader(header);
                }
                if (!contentType.empty()) {
                    resp->setContentTypeString(contentType);
                }
                callback(resp);
                return;
            }

            auto errResp = HttpResponse::newHttpResponse();
            errResp->setStatusCode(k502BadGateway);
            std::string reason;
            switch (result) {
                case ReqResult::Timeout:
                    reason = "Timeout";
                    break;
                case ReqResult::NetworkFailure:
                    reason = "Network failure";
                    break;
                case ReqResult::BadServerAddress:
                    reason = "Bad server address";
                    break;
                default:
                    reason = "Unknown error";
                    break;
            }
            errResp->setBody("502 Bad Gateway: Proxy to " + origin +
                             " failed (" + reason + ")");
            callback(errResp);
        },
        timeout);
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
        if (proxyCfg.timeout <= 0) {
            proxyCfg.timeout = 30;
        }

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
