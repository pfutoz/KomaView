#include "common/version.h"

#include <algorithm>
#include <cctype>
#include <nlohmann/json.hpp>

namespace koma {

SemVer SemVer::Parse(const std::string& text) {
    SemVer v{};
    if (text.empty()) return v;

    size_t i = 0;
    while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
    if (i < text.size() && (text[i] == 'v' || text[i] == 'V')) ++i;
    if (i >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i]))) return v;

    auto read_int = [&](int& out) -> bool {
        if (i >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i]))) return false;
        long long acc = 0;
        while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) {
            acc = acc * 10 + (text[i] - '0');
            if (acc > 999999) return false;
            ++i;
        }
        out = static_cast<int>(acc);
        return true;
    };

    if (!read_int(v.major)) return SemVer{};
    if (i < text.size() && text[i] == '.') {
        ++i;
        if (!read_int(v.minor)) return SemVer{};
    }
    if (i < text.size() && text[i] == '.') {
        ++i;
        if (!read_int(v.patch)) return SemVer{};
    }

    // Allow trailing whitespace or prerelease/build metadata (-beta, +meta), reject arbitrary junk
    if (i < text.size() && text[i] != '-' && text[i] != '+' &&
        !std::isspace(static_cast<unsigned char>(text[i]))) {
        return SemVer{};
    }

    v.valid = true;
    return v;
}

bool SemVer::operator==(const SemVer& o) const {
    return valid && o.valid && major == o.major && minor == o.minor && patch == o.patch;
}

bool SemVer::operator>(const SemVer& o) const {
    if (!valid || !o.valid) return false;
    if (major != o.major) return major > o.major;
    if (minor != o.minor) return minor > o.minor;
    return patch > o.patch;
}

std::string SemVer::ToString() const {
    if (!valid) return "";
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

bool IsTrustedReleaseDownloadUrl(const std::string& url) {
    const std::string prefix = "https://";
    if (url.size() <= prefix.size() || url.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    size_t host_start = prefix.size();
    size_t host_end = url.find('/', host_start);
    std::string host = (host_end == std::string::npos) ? url.substr(host_start) : url.substr(host_start, host_end - host_start);
    std::transform(host.begin(), host.end(), host.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    return host == "github.com" ||
           host == "objects.githubusercontent.com" ||
           host == "release-assets.githubusercontent.com" ||
           host == "github-releases.githubusercontent.com";
}

ParsedReleaseInfo ParseGitHubReleaseJson(const std::string& json_body) {
    ParsedReleaseInfo info{};
    try {
        auto j = nlohmann::json::parse(json_body);
        if (!j.is_object()) return info;

        info.tag_name = j.value("tag_name", "");
        info.version = SemVer::Parse(info.tag_name);
        if (!info.version.valid) return info;

        info.html_url = j.value("html_url", "");
        info.release_notes = j.value("body", "");

        if (j.contains("assets") && j["assets"].is_array()) {
            for (const auto& a : j["assets"]) {
                if (!a.is_object()) continue;
                std::string name = a.value("name", "");
                std::string url = a.value("browser_download_url", "");
                uint64_t size = a.value("size", uint64_t(0));
                if (name.empty() || !IsTrustedReleaseDownloadUrl(url)) continue;

                std::string lower = name;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

                if (lower.find("setup") != std::string::npos && lower.size() >= 4 &&
                    lower.compare(lower.size() - 4, 4, ".exe") == 0) {
                    info.installer_asset = {name, url, size};
                } else if (lower.find("portable") != std::string::npos && lower.size() >= 4 &&
                           lower.compare(lower.size() - 4, 4, ".zip") == 0) {
                    info.portable_asset = {name, url, size};
                }
            }
        }
        info.valid = true;
    } catch (...) {
        return ParsedReleaseInfo{};
    }
    return info;
}

} // namespace koma
