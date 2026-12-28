#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace sws {

namespace fs = std::filesystem;

/// Parsed upstream target from a .swstg [proxy] target value.
struct UpstreamTarget {
    std::string origin;   ///< scheme://authority, e.g. "http://127.0.0.1:3000"
    std::string basePath; ///< Optional base path, "" or "/" or "/prefix" (no trailing slash)
    bool hasPath = false; ///< Whether the target explicitly included a path
};

/// A proxy endpoint resolved for a request.
struct ProxyRoute {
    fs::path configPath; ///< Path to the matching .swstg file
    std::string remainder; ///< Request path after the matched .swstg prefix, e.g. "/image"
};

inline std::string trimCopy(const std::string& value) {
    auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

inline std::string toLowerCopy(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}


inline bool isValidTargetPath(const std::string& path) {
    if (path.empty()) {
        return true;
    }
    if (path.front() != '/') {
        return false;
    }
    if (path == "/") {
        return true;
    }
    if (path.back() == '/') {
        return false; // normalized by the parser
    }
    std::size_t segmentStart = 1;
    while (segmentStart <= path.size()) {
        auto slash = path.find('/', segmentStart);
        const std::string segment = path.substr(
            segmentStart, slash == std::string::npos ? std::string::npos : slash - segmentStart);
        if (segment.empty() || segment == "." || segment == "..") {
            return false;
        }
        for (unsigned char c : segment) {
            if (c <= 0x20 || c >= 0x7f || c == '?' || c == '#' || c == '\\') {
                return false;
            }
        }
        if (slash == std::string::npos) {
            break;
        }
        segmentStart = slash + 1;
    }
    return true;
}

/**
 * @brief Parse a .swstg target such as "http://127.0.0.1:3000" or
 *        "https://backend.internal/base".
 *
 * The scheme is required, query strings and fragments are rejected, and the
 * base path (if any) is kept in raw (already percent-encoded) form.
 */
inline std::optional<UpstreamTarget> parseUpstreamTarget(const std::string& rawTarget) {
    const std::string target = trimCopy(rawTarget);
    const auto schemeEnd = target.find("://");
    if (schemeEnd == std::string::npos) {
        return std::nullopt;
    }

    const std::string scheme = toLowerCopy(target.substr(0, schemeEnd));
    if (scheme != "http" && scheme != "https") {
        return std::nullopt;
    }

    const std::string rest = target.substr(schemeEnd + 3);
    if (rest.empty()) {
        return std::nullopt;
    }

    const auto authorityEnd = rest.find_first_of("/?#");
    const std::string authority =
        rest.substr(0, authorityEnd == std::string::npos ? rest.size() : authorityEnd);
    if (authority.empty() || authority.find('@') != std::string::npos) {
        return std::nullopt;
    }
    for (unsigned char c : authority) {
        if (c <= 0x20 || c >= 0x7f) {
            return std::nullopt;
        }
    }

    std::string pathPart;
    if (authorityEnd != std::string::npos) {
        if (rest[authorityEnd] != '/') {
            return std::nullopt; // query/fragment directly after authority
        }
        pathPart = rest.substr(authorityEnd);
    }
    if (pathPart.find_first_of("?#") != std::string::npos) {
        return std::nullopt;
    }
    while (pathPart.size() > 1 && pathPart.back() == '/') {
        pathPart.pop_back();
    }
    if (!isValidTargetPath(pathPart)) {
        return std::nullopt;
    }

    return UpstreamTarget{scheme + "://" + authority, pathPart, !pathPart.empty()};
}

inline bool isUnreservedPathChar(unsigned char c) {
    return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~';
}

inline bool isSubDelimPathChar(unsigned char c) {
    switch (c) {
        case '!':
        case '$':
        case '&':
        case '\'':
        case '(':
        case ')':
        case '*':
        case '+':
        case ',':
        case ';':
        case '=':
            return true;
        default:
            return false;
    }
}

/**
 * @brief Percent-encode a decoded URL path for use as an HTTP request target.
 *
 * '/' separators and RFC 3986 pchar characters are preserved. Callers pass
 * already-decoded paths; a literal '%' is encoded as "%25".
 */
inline std::string encodePath(const std::string& decodedPath) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string encoded;
    encoded.reserve(decodedPath.size());
    for (unsigned char c : decodedPath) {
        if (isUnreservedPathChar(c) || isSubDelimPathChar(c) || c == ':' || c == '@') {
            encoded.push_back(static_cast<char>(c));
        } else if (c == '/') {
            encoded.push_back('/');
        } else {
            encoded.push_back('%');
            encoded.push_back(kHex[c >> 4]);
            encoded.push_back(kHex[c & 0x0F]);
        }
    }
    return encoded;
}

/**
 * @brief Walk up the request path looking for a matching .swstg file.
 *
 * For "api/upload/image", checks "api/upload/image.swstg", then
 * "api/upload.swstg", then "api.swstg". The deepest match wins, and the
 * remainder is the request path after the matched prefix. Component
 * boundaries are respected, so "api/uploader" never matches "api/upload.swstg".
 */
inline std::optional<ProxyRoute> findProxyRoute(const fs::path& root,
                                                const std::string& relativePath) {
    std::string clean = relativePath;
    while (!clean.empty() && clean.back() == '/') {
        clean.pop_back();
    }
    if (clean.empty()) {
        return std::nullopt;
    }

    std::string prefix = clean;
    while (!prefix.empty()) {
        const fs::path candidate = root / fs::path(prefix + ".swstg");
        std::error_code ec;
        if (fs::is_regular_file(candidate, ec)) {
            return ProxyRoute{candidate, clean.substr(prefix.size())};
        }
        const auto slash = prefix.rfind('/');
        if (slash == std::string::npos) {
            break;
        }
        prefix = prefix.substr(0, slash);
    }
    return std::nullopt;
}

/**
 * @brief Build the upstream request path for a proxy route.
 *
 * Mirrors nginx `proxy_pass` behaviour:
 * - Target without a path (e.g. "http://backend:3000") forwards the original
 *   request path unchanged.
 * - Target with an explicit path (e.g. "http://backend:3000/" or
 *   "http://backend:3000/v1") replaces the matched .swstg prefix with that
 *   path, so the remainder is appended to it.
 */
inline std::string buildUpstreamPath(const UpstreamTarget& target,
                                     const std::string& requestPath,
                                     const std::string& remainder) {
    if (!target.hasPath) {
        std::string path = "/";
        if (!requestPath.empty()) {
            path += encodePath(requestPath);
        }
        return path;
    }

    std::string path = target.basePath; // "/" or "/prefix"
    if (!remainder.empty()) {
        if (path == "/") {
            path = encodePath(remainder);
        } else {
            path += encodePath(remainder);
        }
    }
    if (path.empty()) {
        path = "/";
    }
    return path;
}

} // namespace sws
