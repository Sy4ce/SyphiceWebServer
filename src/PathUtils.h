#pragma once

#include <filesystem>
#include <string>
#include <system_error>

namespace sws {

namespace fs = std::filesystem;

/// Result of resolving a request path against a virtual server document root.
enum class PathResolveResult {
    Ok,
    Forbidden,  ///< The path escapes the document root (traversal / symlink).
    Invalid,    ///< The path cannot be resolved by the filesystem layer.
};

/// A request path resolved to a location inside a document root.
struct ResolvedPath {
    fs::path absolute;    ///< Canonical-ish absolute path (symlinks resolved).
    std::string relative; ///< Path relative to the root, using '/' separators.
};

/**
 * @brief Resolve a request path inside a document root.
 *
 * The path is normalized with std::filesystem::weakly_canonical so that
 * ".." segments and symlinks are resolved before the containment check. Any
 * result outside the document root (including other drives, root-absolute
 * paths and escaping symlinks) is reported as Forbidden.
 */
inline PathResolveResult resolvePathWithinRoot(const fs::path& root,
                                               const std::string& requestPath,
                                               ResolvedPath& out) {
    if (requestPath.find('\0') != std::string::npos) {
        return PathResolveResult::Invalid;
    }

    std::error_code ec;
    fs::path rootAbs = fs::absolute(root, ec);
    if (ec) {
        return PathResolveResult::Invalid;
    }
    rootAbs = fs::weakly_canonical(rootAbs, ec);
    if (ec) {
        return PathResolveResult::Invalid;
    }

    fs::path rel(requestPath);
    if (rel.is_absolute() || rel.has_root_name() || rel.has_root_directory()) {
        return PathResolveResult::Forbidden;
    }

    fs::path normalized = fs::weakly_canonical(rootAbs / rel, ec);
    if (ec) {
        return PathResolveResult::Invalid;
    }

    fs::path relative = normalized.lexically_relative(rootAbs);
    if (relative.empty()) {
        if (normalized == rootAbs) {
            relative = ".";
        } else {
            return PathResolveResult::Forbidden;
        }
    }
    if (relative.is_absolute()) {
        return PathResolveResult::Forbidden;
    }
    for (const auto& part : relative) {
        if (part == "..") {
            return PathResolveResult::Forbidden;
        }
    }

    out.absolute = normalized;
    out.relative = (relative == ".") ? std::string() : relative.generic_string();
    return PathResolveResult::Ok;
}

} // namespace sws
