#pragma once

#include <string>

#ifndef KOMA_APP_VERSION
#define KOMA_APP_VERSION "1.3.1"
#endif

#ifndef KOMA_GITHUB_OWNER
#define KOMA_GITHUB_OWNER "pfutoz"
#endif

#ifndef KOMA_GITHUB_REPO
#define KOMA_GITHUB_REPO "KomaView"
#endif

namespace koma {

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    bool valid = false;

    static SemVer Parse(const std::string& text);
    bool operator==(const SemVer& o) const;
    bool operator!=(const SemVer& o) const { return !(*this == o); }
    bool operator>(const SemVer& o) const;
    bool operator<(const SemVer& o) const { return o > *this; }
    bool operator>=(const SemVer& o) const { return !(*this < o); }
    bool operator<=(const SemVer& o) const { return !(*this > o); }
    std::string ToString() const;
};

struct ReleaseAssetInfo {
    std::string name;
    std::string download_url;
    uint64_t size_bytes = 0;
};

struct ParsedReleaseInfo {
    bool valid = false;
    std::string tag_name;
    SemVer version;
    std::string html_url;
    std::string release_notes;
    ReleaseAssetInfo installer_asset; // KomaView-Setup-x64.exe
    ReleaseAssetInfo portable_asset;  // KomaView-Portable-x64.zip
};

// Pure helper functions (unit-tested without network access)
bool IsTrustedReleaseDownloadUrl(const std::string& url);
ParsedReleaseInfo ParseGitHubReleaseJson(const std::string& json_body);

} // namespace koma
