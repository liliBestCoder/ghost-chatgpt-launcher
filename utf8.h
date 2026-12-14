#pragma once
#include <string>
#include <stdexcept>

inline std::wstring StringToWChar(const std::string &s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, nullptr, 0);
    if (!n || s.find('\0') != std::string::npos)
        throw std::invalid_argument("invalid UTF-8");
    std::wstring value(n, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.c_str(), -1, value.data(), n);
    value.pop_back();
    return value;
}
inline std::string WCharToString(const wchar_t *s) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, nullptr, 0, nullptr, nullptr);
    if (!n)
        throw std::invalid_argument("invalid UTF-16");
    std::string value(n, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, value.data(), n, nullptr, nullptr);
    value.pop_back();
    return value;
}
