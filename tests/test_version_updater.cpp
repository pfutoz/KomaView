#include "common/version.h"

#include <gtest/gtest.h>

using namespace koma;

TEST(VersionUpdaterTest, SemVerParseValid) {
    auto v1 = SemVer::Parse("v1.2.1");
    EXPECT_TRUE(v1.valid);
    EXPECT_EQ(v1.major, 1);
    EXPECT_EQ(v1.minor, 2);
    EXPECT_EQ(v1.patch, 1);
    EXPECT_EQ(v1.ToString(), "1.2.1");

    auto v2 = SemVer::Parse("1.3.0");
    EXPECT_TRUE(v2.valid);
    EXPECT_EQ(v2.major, 1);
    EXPECT_EQ(v2.minor, 3);
    EXPECT_EQ(v2.patch, 0);

    auto v3 = SemVer::Parse("V2.10.4-rc1");
    EXPECT_TRUE(v3.valid);
    EXPECT_EQ(v3.major, 2);
    EXPECT_EQ(v3.minor, 10);
    EXPECT_EQ(v3.patch, 4);
}

TEST(VersionUpdaterTest, SemVerParseInvalid) {
    EXPECT_FALSE(SemVer::Parse("").valid);
    EXPECT_FALSE(SemVer::Parse("abc").valid);
    EXPECT_FALSE(SemVer::Parse("v").valid);
    EXPECT_FALSE(SemVer::Parse("1.2.3xyz").valid);
}

TEST(VersionUpdaterTest, SemVerComparison) {
    auto v121 = SemVer::Parse("v1.2.1");
    auto v1210 = SemVer::Parse("v1.2.10");
    auto v130 = SemVer::Parse("v1.3.0");
    auto v200 = SemVer::Parse("2.0.0");

    EXPECT_TRUE(v1210 > v121);
    EXPECT_TRUE(v130 > v1210);
    EXPECT_TRUE(v200 > v130);
    EXPECT_FALSE(v130 > v130);
    EXPECT_EQ(v130, SemVer::Parse("1.3.0"));
}

TEST(VersionUpdaterTest, TrustedDownloadUrlValidation) {
    EXPECT_TRUE(IsTrustedReleaseDownloadUrl("https://github.com/pfutoz/KomaView/releases/download/v1.3.0/KomaView-Setup-x64.exe"));
    EXPECT_TRUE(IsTrustedReleaseDownloadUrl("https://objects.githubusercontent.com/github-production-release-asset/12345"));
    EXPECT_TRUE(IsTrustedReleaseDownloadUrl("https://release-assets.githubusercontent.com/file.exe"));

    EXPECT_FALSE(IsTrustedReleaseDownloadUrl("http://github.com/pfutoz/KomaView/releases/download/v1.3.0/KomaView-Setup-x64.exe"));
    EXPECT_FALSE(IsTrustedReleaseDownloadUrl("https://evil.example.com/KomaView-Setup-x64.exe"));
    EXPECT_FALSE(IsTrustedReleaseDownloadUrl("file:///C:/temp/setup.exe"));
}

TEST(VersionUpdaterTest, ParseGitHubReleaseJsonSelectsInnoAndPortableAssets) {
    const std::string sample = R"({
        "tag_name": "v1.4.0",
        "html_url": "https://github.com/pfutoz/KomaView/releases/tag/v1.4.0",
        "body": "Release notes for v1.4.0",
        "assets": [
            {
                "name": "KomaView-Setup-x64.exe",
                "browser_download_url": "https://github.com/pfutoz/KomaView/releases/download/v1.4.0/KomaView-Setup-x64.exe",
                "size": 45678901
            },
            {
                "name": "KomaView-Portable-x64.zip",
                "browser_download_url": "https://github.com/pfutoz/KomaView/releases/download/v1.4.0/KomaView-Portable-x64.zip",
                "size": 56789012
            },
            {
                "name": "untrusted-setup.exe",
                "browser_download_url": "https://untrusted.example.org/untrusted-setup.exe",
                "size": 100
            }
        ]
    })";

    auto rel = ParseGitHubReleaseJson(sample);
    ASSERT_TRUE(rel.valid);
    EXPECT_EQ(rel.tag_name, "v1.4.0");
    EXPECT_EQ(rel.version, SemVer::Parse("1.4.0"));
    EXPECT_EQ(rel.installer_asset.name, "KomaView-Setup-x64.exe");
    EXPECT_EQ(rel.installer_asset.size_bytes, 45678901u);
    EXPECT_EQ(rel.portable_asset.name, "KomaView-Portable-x64.zip");
    EXPECT_EQ(rel.portable_asset.size_bytes, 56789012u);
}

TEST(VersionUpdaterTest, ParseGitHubReleaseJsonRejectsInvalidPayload) {
    EXPECT_FALSE(ParseGitHubReleaseJson("not json").valid);
    EXPECT_FALSE(ParseGitHubReleaseJson("{}").valid);
    EXPECT_FALSE(ParseGitHubReleaseJson(R"({"tag_name": "invalid"})").valid);
}
