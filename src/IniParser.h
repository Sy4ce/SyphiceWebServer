#pragma once

#include <map>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cctype>

/**
 * @brief A simple INI file parser.
 *
 * Supports:
 * - Sections: [section_name]
 * - Key-value pairs: key = value
 * - Comments: lines starting with ';' or '#'
 * - Whitespace trimming around keys, values, and section names
 */
class IniParser {
public:
    /// Section data: key -> value mapping
    using Section = std::map<std::string, std::string>;
    /// Full config: section_name -> Section mapping
    using Config = std::map<std::string, Section>;

    /**
     * @brief Parse an INI file and return the config data.
     * @param filepath Path to the INI file
     * @return Parsed configuration
     * @throws std::runtime_error if the file cannot be opened
     */
    static Config parse(const std::string& filepath) {
        Config config;
        std::ifstream file(filepath);
        if (!file.is_open()) {
            throw std::runtime_error("Cannot open config file: " + filepath);
        }

        std::string line;
        std::string currentSection;
        int lineNum = 0;

        while (std::getline(file, line)) {
            lineNum++;
            line = trim(line);

            // Skip empty lines and comments
            if (line.empty() || line[0] == ';' || line[0] == '#') {
                continue;
            }

            // Section header
            if (line[0] == '[' && line.back() == ']') {
                currentSection = line.substr(1, line.size() - 2);
                currentSection = trim(currentSection);
                continue;
            }

            // Key-value pair
            auto eqPos = line.find('=');
            if (eqPos != std::string::npos) {
                std::string key = trim(line.substr(0, eqPos));
                std::string value = trim(line.substr(eqPos + 1));
                if (!key.empty() && !currentSection.empty()) {
                    config[currentSection][key] = value;
                }
            }
        }

        return config;
    }

    /**
     * @brief Get a value from config with a default fallback.
     * @param config The parsed config
     * @param section Section name
     * @param key Key name
     * @param defaultValue Default value if not found
     * @return The value or default
     */
    static std::string get(const Config& config,
                           const std::string& section,
                           const std::string& key,
                           const std::string& defaultValue = "") {
        auto secIt = config.find(section);
        if (secIt != config.end()) {
            auto keyIt = secIt->second.find(key);
            if (keyIt != secIt->second.end()) {
                return keyIt->second;
            }
        }
        return defaultValue;
    }

    /**
     * @brief Get an integer value from config with a default fallback.
     */
    static int getInt(const Config& config,
                      const std::string& section,
                      const std::string& key,
                      int defaultValue = 0) {
        std::string val = get(config, section, key);
        if (val.empty()) return defaultValue;
        try {
            return std::stoi(val);
        } catch (...) {
            return defaultValue;
        }
    }

    /**
     * @brief Get a boolean value from config with a default fallback.
     * Accepts "true", "yes", "1", "on" (case-insensitive).
     */
    static bool getBool(const Config& config,
                        const std::string& section,
                        const std::string& key,
                        bool defaultValue = false) {
        std::string val = get(config, section, key);
        if (val.empty()) return defaultValue;
        std::string lower = val;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        return (lower == "true" || lower == "yes" || lower == "1" || lower == "on");
    }

private:
    /// Trim leading and trailing whitespace
    static std::string trim(const std::string& str) {
        auto start = std::find_if_not(str.begin(), str.end(),
                                      [](unsigned char c) { return std::isspace(c); });
        auto end = std::find_if_not(str.rbegin(), str.rend(),
                                     [](unsigned char c) { return std::isspace(c); }).base();
        return (start < end) ? std::string(start, end) : std::string();
    }
};
