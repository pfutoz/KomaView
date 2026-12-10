#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace koma {

inline std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), len);
    return out;
}

inline std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), len, nullptr, nullptr);
    return out;
}

inline std::wstring ToLowerWide(std::wstring s) {
    for (auto& ch : s) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return s;
}

inline std::wstring GetExtensionLower(const std::wstring& path) {
    auto slash = path.find_last_of(L"\\/|");
    auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        return {};
    }
    return ToLowerWide(path.substr(dot));
}

inline bool IsImageExtension(const std::wstring& ext_lower) {
    static const wchar_t* kExts[] = {
        L".jpg", L".jpeg", L".png", L".webp", L".bmp",
        L".gif", L".tif", L".tiff", L".avif", L".heic",
        L".heif", L".jxl", L".jfif"
    };
    for (const auto* e : kExts) {
        if (ext_lower == e) return true;
    }
    return false;
}

inline bool IsArchiveExtension(const std::wstring& ext_lower) {
    static const wchar_t* kExts[] = {
        L".zip", L".cbz", L".rar", L".cbr", L".7z",
        L".cb7", L".tar", L".gz", L".bz2", L".xz",
        L".lzh", L".lha", L".iso"
    };
    for (const auto* e : kExts) {
        if (ext_lower == e) return true;
    }
    return false;
}

inline bool IsPdfExtension(const std::wstring& ext_lower) {
    return ext_lower == L".pdf";
}

// Virtual path uses '|' to delimit nested archive layers:
// e.g. "D:\Manga\Series.zip|Vol01.rar|Chapter01\001.jpg"
struct PageEntry {
    int index = -1;
    std::wstring virtual_path;   // Full virtual path with '|' archive delimiters
    std::wstring display_name;   // Leaf file name
    std::wstring container_path; // Parent folder or archive chain for grouping in sidebar
    uint64_t file_size = 0;
    int depth = 0;               // Archive nesting depth (0 = filesystem)
};

struct DecodedImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;   // RGBA8 tightly packed (width * height * 4)
    std::string error;

    bool Valid() const { return width > 0 && height > 0 && rgba.size() == static_cast<size_t>(width) * height * 4; }
    size_t ByteSize() const { return rgba.size(); }
};

struct TreeNode {
    std::wstring name;
    std::wstring full_path;
    bool is_container = false; // directory or archive
    int first_page_index = -1;
    int page_count = 0;
    std::vector<TreeNode> children;
};

} // namespace koma
