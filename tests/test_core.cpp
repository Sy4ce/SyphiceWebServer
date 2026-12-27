#include "ConfigManager.h"
#include "IniParser.h"
#include "PathUtils.h"
#include "ProxyUtils.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::cerr << __FILE__ << ":" << __LINE__                      \
                      << " CHECK failed: " #condition << std::endl;               \
            ++g_failures;                                                         \
        }                                                                         \
    } while (false)

struct TempDir {
    fs::path path;

    TempDir() {
        static int counter = 0;
        const auto stamp =
            std::chrono::high_resolution_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("sws-test-" + std::to_string(stamp) + "-" + std::to_string(++counter));
        fs::create_directories(path);
    }

    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << content;
}

void testIniParser() {
    TempDir dir;
    const fs::path configPath = dir.path / "test.ini";
    writeFile(configPath,
              "; leading comment\n"
              "[server] ; section comment\n"
              "domain = Example.COM ; trailing comment\n"
              "root = \"www/example.com\" ; quoted value\n"
              "url = http://example.com/a#frag\n"
              "custom = value ; comment\n"
              "\n"
              "[proxy]\n"
              "target = http://127.0.0.1:3000   ; inline comment\n"
              "timeout = 15\n");

    const auto cfg = IniParser::parse(configPath.string());
    CHECK(IniParser::get(cfg, "server", "domain") == "Example.COM");
    CHECK(IniParser::get(cfg, "server", "root") == "www/example.com");
    CHECK(IniParser::get(cfg, "server", "url") == "http://example.com/a#frag");
    CHECK(IniParser::get(cfg, "server", "custom") == "value");
    CHECK(IniParser::get(cfg, "proxy", "target") == "http://127.0.0.1:3000");
    CHECK(IniParser::getInt(cfg, "proxy", "timeout", 0) == 15);

    bool threw = false;
    try {
        IniParser::parse((dir.path / "missing.ini").string());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void testProxyTargetParsing() {
    auto target = sws::parseUpstreamTarget("http://127.0.0.1:3000");
    CHECK(target.has_value());
    CHECK(target->origin == "http://127.0.0.1:3000");
    CHECK(target->basePath.empty());
    CHECK(!target->hasPath);

    target = sws::parseUpstreamTarget("https://backend.internal/base/");
    CHECK(target.has_value());
    CHECK(target->origin == "https://backend.internal");
    CHECK(target->basePath == "/base");
    CHECK(target->hasPath);

    target = sws::parseUpstreamTarget("HTTP://Example.com:8080/");
    CHECK(target.has_value());
    CHECK(target->origin == "http://Example.com:8080");
    CHECK(target->basePath == "/");
    CHECK(target->hasPath);

    target = sws::parseUpstreamTarget("http://[::1]:8080");
    CHECK(target.has_value());
    CHECK(target->origin == "http://[::1]:8080");
    CHECK(!target->hasPath);

    CHECK(!sws::parseUpstreamTarget("127.0.0.1:3000").has_value());
    CHECK(!sws::parseUpstreamTarget("ftp://backend").has_value());
    CHECK(!sws::parseUpstreamTarget("http://").has_value());
    CHECK(!sws::parseUpstreamTarget("http://host?x=1").has_value());
    CHECK(!sws::parseUpstreamTarget("http://host/base?x=1").has_value());
    CHECK(!sws::parseUpstreamTarget("http://host/base#frag").has_value());
    CHECK(!sws::parseUpstreamTarget("http://user@host").has_value());
    CHECK(!sws::parseUpstreamTarget("http://host/../x").has_value());
    CHECK(!sws::parseUpstreamTarget("http://host/a//b").has_value());

    // Target without a path preserves the original request path.
    const sws::UpstreamTarget preserve{"http://h", "", false};
    CHECK(sws::buildUpstreamPath(preserve, "", "") == "/");
    CHECK(sws::buildUpstreamPath(preserve, "api/upload", "") == "/api/upload");
    CHECK(sws::buildUpstreamPath(preserve, "api/upload/image", "/image") ==
          "/api/upload/image");
    CHECK(sws::buildUpstreamPath(preserve, "api/upload/image x", "/image x") ==
          "/api/upload/image%20x");
    CHECK(sws::buildUpstreamPath(preserve, "api/upload/a?b#c", "/a?b#c") ==
          "/api/upload/a%3Fb%23c");

    // Target with "/" replaces the matched prefix with "/".
    const sws::UpstreamTarget replaceRoot{"http://h", "/", true};
    CHECK(sws::buildUpstreamPath(replaceRoot, "api/upload", "") == "/");
    CHECK(sws::buildUpstreamPath(replaceRoot, "api/upload/image", "/image") == "/image");
    CHECK(sws::buildUpstreamPath(replaceRoot, "api/upload/image", "/") == "/");

    // Target with a base path replaces the matched prefix with that path.
    const sws::UpstreamTarget withBase{"http://h", "/v1", true};
    CHECK(sws::buildUpstreamPath(withBase, "api/upload", "") == "/v1");
    CHECK(sws::buildUpstreamPath(withBase, "api/upload/image", "/image") == "/v1/image");
    CHECK(sws::buildUpstreamPath(withBase, "api/upload/image", "/") == "/v1/");
    CHECK(sws::encodePath("/a b%c") == "/a%20b%25c");
}

void testProxyRouteResolution() {
    TempDir dir;
    const fs::path root = dir.path / "www";
    writeFile(root / "api" / "upload.swstg", "[proxy]\ntarget = http://127.0.0.1:3000\n");
    writeFile(root / "api" / "upload" / "image.swstg",
              "[proxy]\ntarget = http://127.0.0.1:3001\n");
    writeFile(root / ".swstg", "[proxy]\ntarget = http://127.0.0.1:3002\n");

    auto route = sws::findProxyRoute(root, "api/upload");
    CHECK(route.has_value());
    CHECK(route->configPath.filename() == "upload.swstg");
    CHECK(route->remainder.empty());

    route = sws::findProxyRoute(root, "api/upload/image");
    CHECK(route.has_value());
    CHECK(route->configPath.filename() == "image.swstg");
    CHECK(route->remainder.empty());

    route = sws::findProxyRoute(root, "api/upload/image/x");
    CHECK(route.has_value());
    CHECK(route->configPath.filename() == "image.swstg");
    CHECK(route->remainder == "/x");

    route = sws::findProxyRoute(root, "api/upload/other");
    CHECK(route.has_value());
    CHECK(route->configPath.filename() == "upload.swstg");
    CHECK(route->remainder == "/other");

    route = sws::findProxyRoute(root, "api/upload/");
    CHECK(route.has_value());
    CHECK(route->configPath.filename() == "upload.swstg");
    CHECK(route->remainder.empty());

    // Component boundaries must be respected.
    CHECK(!sws::findProxyRoute(root, "api/uploader").has_value());
    CHECK(!sws::findProxyRoute(root, "api/uploader/x").has_value());

    // A root-level .swstg is not treated as a catch-all endpoint.
    CHECK(!sws::findProxyRoute(root, "static/index.html").has_value());
    CHECK(!sws::findProxyRoute(root, "").has_value());
}

void testPathResolution() {
    TempDir dir;
    const fs::path root = dir.path / "www";
    writeFile(root / "sub" / "file.txt", "hello");
    writeFile(dir.path / "outside.txt", "secret");

    sws::ResolvedPath resolved;

    CHECK(sws::resolvePathWithinRoot(root, "sub/file.txt", resolved) ==
          sws::PathResolveResult::Ok);
    CHECK(resolved.relative == "sub/file.txt");

    CHECK(sws::resolvePathWithinRoot(root, "sub/../sub/file.txt", resolved) ==
          sws::PathResolveResult::Ok);
    CHECK(resolved.relative == "sub/file.txt");

    CHECK(sws::resolvePathWithinRoot(root, "sub", resolved) ==
          sws::PathResolveResult::Ok);
    CHECK(resolved.relative == "sub");

    CHECK(sws::resolvePathWithinRoot(root, "", resolved) == sws::PathResolveResult::Ok);
    CHECK(resolved.relative.empty());

    CHECK(sws::resolvePathWithinRoot(root, "../outside.txt", resolved) ==
          sws::PathResolveResult::Forbidden);
    CHECK(sws::resolvePathWithinRoot(root, "sub/../../outside.txt", resolved) ==
          sws::PathResolveResult::Forbidden);
    CHECK(sws::resolvePathWithinRoot(root, "/etc/passwd", resolved) ==
          sws::PathResolveResult::Forbidden);
    CHECK(sws::resolvePathWithinRoot(root, std::string("bad\0name", 8), resolved) ==
          sws::PathResolveResult::Invalid);

    std::error_code ec;
    fs::create_symlink(dir.path / "outside.txt", root / "link.txt", ec);
    if (!ec) {
        CHECK(sws::resolvePathWithinRoot(root, "link.txt", resolved) ==
              sws::PathResolveResult::Forbidden);
    } else {
        std::cout << "[info] Symlink test skipped (cannot create symlink)" << std::endl;
    }
}

void testConfigManager() {
    TempDir dir;
    const fs::path sites = dir.path / "sites";
    const fs::path docRoot = dir.path / "www" / "example.com";
    fs::create_directories(docRoot);
    fs::create_directories(sites);

    writeFile(dir.path / "sws.ini",
              "[global]\n"
              "port = 8080 ; test port\n"
              "threads = 2\n"
              "vhosts_dir = \"" + sites.string() + "\"\n");
    writeFile(sites / "example.com.ini",
              "[server]\n"
              "domain = Example.COM\n"
              "root = " + docRoot.string() + "\n"
              "port = 0\n"
              "[ssl]\n"
              "enable = false\n");
    writeFile(sites / "secure.example.com.ini",
              "[server]\n"
              "domain = secure.example.com\n"
              "root = " + docRoot.string() + "\n"
              "port = 8443\n"
              "[ssl]\n"
              "enable = true\n"
              "cert_file = cert.pem\n"
              "key_file = key.pem\n");
    writeFile(sites / "default-tls.example.com.ini",
              "[server]\n"
              "domain = default-tls.example.com\n"
              "root = " + docRoot.string() + "\n"
              "port = 0\n"
              "[ssl]\n"
              "enable = true\n"
              "cert_file = cert.pem\n"
              "key_file = key.pem\n");

    ConfigManager manager;
    manager.loadGlobalConfig((dir.path / "sws.ini").string());
    manager.loadVirtualServers();
    CHECK(manager.getVirtualServers().size() == 3);

    const auto* plain = manager.findVirtualServer("example.com:8080", 8080, false);
    CHECK(plain != nullptr);
    CHECK(manager.findVirtualServer("EXAMPLE.COM", 8080, false) != nullptr);
    CHECK(manager.findVirtualServer("example.com.", 8080, false) != nullptr);
    CHECK(manager.findVirtualServer("example.com", 8080, true) == nullptr);
    CHECK(manager.findVirtualServer("example.com", 80, false) == nullptr);
    CHECK(manager.findVirtualServer("other.example", 8080, false) == nullptr);
    CHECK(manager.findDefaultVirtualServer(8080, false) != nullptr);
    CHECK(manager.findDefaultVirtualServer(8080, true) == nullptr);
    if (plain != nullptr) {
        CHECK(manager.getListenPort(*plain) == 8080);
    }

    const auto* secure =
        manager.findVirtualServer("secure.example.com:8443", 8443, true);
    CHECK(secure != nullptr);
    CHECK(manager.findVirtualServer("secure.example.com", 8443, false) == nullptr);
    if (secure != nullptr) {
        CHECK(manager.getListenPort(*secure) == 8443);
    }

    const auto* defaultTls =
        manager.findVirtualServer("default-tls.example.com", 443, true);
    CHECK(defaultTls != nullptr);
    if (defaultTls != nullptr) {
        CHECK(manager.getListenPort(*defaultTls) == 443);
    }
}

} // namespace

int main() {
    testIniParser();
    testProxyTargetParsing();
    testProxyRouteResolution();
    testPathResolution();
    testConfigManager();

    if (g_failures != 0) {
        std::cerr << g_failures << " test assertion(s) failed." << std::endl;
        return 1;
    }
    std::cout << "All core tests passed." << std::endl;
    return 0;
}
