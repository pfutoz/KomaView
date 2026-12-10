#pragma once

#include <string>
#include <vector>

namespace koma {

// Explorer-compatible natural sort comparator using Windows StrCmpLogicalW.
int CompareNatural(const std::wstring& a, const std::wstring& b);

// Segment-aware natural sort comparator for virtual paths containing '\', '/', or '|'.
// Ensures folders/archives and nested pages sort naturally at every hierarchy level.
int CompareVirtualPathNatural(const std::wstring& a, const std::wstring& b);

bool LessNatural(const std::wstring& a, const std::wstring& b);
bool LessVirtualPathNatural(const std::wstring& a, const std::wstring& b);

std::vector<std::wstring> SplitVirtualPath(const std::wstring& path);

} // namespace koma
