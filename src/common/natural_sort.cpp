#include "common/natural_sort.h"

#include <windows.h>
#include <shlwapi.h>

namespace koma {

int CompareNatural(const std::wstring& a, const std::wstring& b) {
    return StrCmpLogicalW(a.c_str(), b.c_str());
}

std::vector<std::wstring> SplitVirtualPath(const std::wstring& path) {
    std::vector<std::wstring> segments;
    size_t start = 0;
    while (start < path.size()) {
        size_t pos = path.find_first_of(L"\\/|", start);
        if (pos == std::wstring::npos) {
            if (start < path.size()) {
                segments.push_back(path.substr(start));
            }
            break;
        }
        if (pos > start) {
            segments.push_back(path.substr(start, pos - start));
        }
        start = pos + 1;
    }
    return segments;
}

int CompareVirtualPathNatural(const std::wstring& a, const std::wstring& b) {
    auto seg_a = SplitVirtualPath(a);
    auto seg_b = SplitVirtualPath(b);
    size_t min_len = seg_a.size() < seg_b.size() ? seg_a.size() : seg_b.size();
    for (size_t i = 0; i < min_len; ++i) {
        int cmp = StrCmpLogicalW(seg_a[i].c_str(), seg_b[i].c_str());
        if (cmp != 0) return cmp;
    }
    if (seg_a.size() < seg_b.size()) return -1;
    if (seg_a.size() > seg_b.size()) return 1;
    return 0;
}

bool LessNatural(const std::wstring& a, const std::wstring& b) {
    return CompareNatural(a, b) < 0;
}

bool LessVirtualPathNatural(const std::wstring& a, const std::wstring& b) {
    return CompareVirtualPathNatural(a, b) < 0;
}

} // namespace koma
