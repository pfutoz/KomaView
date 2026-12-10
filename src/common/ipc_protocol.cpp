#include "common/ipc_protocol.h"

#include <cstring>

namespace koma::ipc {

namespace {

bool WriteExact(HANDLE h, const void* buf, DWORD bytes) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    DWORD total = 0;
    while (total < bytes) {
        DWORD written = 0;
        if (!WriteFile(h, p + total, bytes - total, &written, nullptr) || written == 0) {
            return false;
        }
        total += written;
    }
    return true;
}

bool ReadExact(HANDLE h, void* buf, DWORD bytes) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    DWORD total = 0;
    while (total < bytes) {
        DWORD read_bytes = 0;
        if (!ReadFile(h, p + total, bytes - total, &read_bytes, nullptr) || read_bytes == 0) {
            return false;
        }
        total += read_bytes;
    }
    return true;
}

} // namespace

bool WriteMessage(HANDLE pipe, const std::string& payload) {
    if (pipe == INVALID_HANDLE_VALUE || pipe == nullptr) return false;
    uint32_t len = static_cast<uint32_t>(payload.size());
    if (!WriteExact(pipe, &len, sizeof(len))) return false;
    if (len > 0 && !WriteExact(pipe, payload.data(), len)) return false;
    return true;
}

bool ReadMessage(HANDLE pipe, std::string& out_payload) {
    if (pipe == INVALID_HANDLE_VALUE || pipe == nullptr) return false;
    uint32_t len = 0;
    if (!ReadExact(pipe, &len, sizeof(len))) return false;
    // Safety cap: 64 MB max control JSON payload
    if (len > 64u * 1024u * 1024u) return false;
    out_payload.resize(len);
    if (len > 0 && !ReadExact(pipe, out_payload.data(), len)) return false;
    return true;
}

SharedMemoryBuffer::~SharedMemoryBuffer() {
    Close();
}

SharedMemoryBuffer::SharedMemoryBuffer(SharedMemoryBuffer&& other) noexcept
    : mapping_(other.mapping_), data_(other.data_), size_(other.size_) {
    other.mapping_ = nullptr;
    other.data_ = nullptr;
    other.size_ = 0;
}

SharedMemoryBuffer& SharedMemoryBuffer::operator=(SharedMemoryBuffer&& other) noexcept {
    if (this != &other) {
        Close();
        mapping_ = other.mapping_;
        data_ = other.data_;
        size_ = other.size_;
        other.mapping_ = nullptr;
        other.data_ = nullptr;
        other.size_ = 0;
    }
    return *this;
}

bool SharedMemoryBuffer::Create(const std::wstring& name, size_t size_bytes) {
    Close();
    if (size_bytes == 0) return false;
    DWORD high = static_cast<DWORD>((size_bytes >> 32) & 0xFFFFFFFF);
    DWORD low = static_cast<DWORD>(size_bytes & 0xFFFFFFFF);
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, high, low, name.c_str());
    if (!mapping_) return false;
    data_ = static_cast<uint8_t*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, size_bytes));
    if (!data_) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
        return false;
    }
    size_ = size_bytes;
    return true;
}

bool SharedMemoryBuffer::Open(const std::wstring& name, size_t size_bytes) {
    Close();
    if (size_bytes == 0) return false;
    mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    if (!mapping_) return false;
    data_ = static_cast<uint8_t*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, size_bytes));
    if (!data_) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
        return false;
    }
    size_ = size_bytes;
    return true;
}

void SharedMemoryBuffer::Close() {
    if (data_) {
        UnmapViewOfFile(data_);
        data_ = nullptr;
    }
    if (mapping_) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    size_ = 0;
}

} // namespace koma::ipc
