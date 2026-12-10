#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace koma::ipc {

// Length-prefixed UTF-8 JSON message framing over Windows Named Pipe.
bool WriteMessage(HANDLE pipe, const std::string& payload);
bool ReadMessage(HANDLE pipe, std::string& out_payload);

// Shared memory helper for zero-copy RGBA image transfer between KomaWorker and KomaView.
class SharedMemoryBuffer {
public:
    SharedMemoryBuffer() = default;
    ~SharedMemoryBuffer();

    SharedMemoryBuffer(const SharedMemoryBuffer&) = delete;
    SharedMemoryBuffer& operator=(const SharedMemoryBuffer&) = delete;
    SharedMemoryBuffer(SharedMemoryBuffer&& other) noexcept;
    SharedMemoryBuffer& operator=(SharedMemoryBuffer&& other) noexcept;

    bool Create(const std::wstring& name, size_t size_bytes);
    bool Open(const std::wstring& name, size_t size_bytes);
    void Close();

    uint8_t* Data() { return data_; }
    const uint8_t* Data() const { return data_; }
    size_t Size() const { return size_; }
    bool Valid() const { return mapping_ != nullptr && data_ != nullptr; }

private:
    HANDLE mapping_ = nullptr;
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
};

} // namespace koma::ipc
