#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace nm {
class MappedFile {
public:
    explicit MappedFile(const std::string& path);
    ~MappedFile();

    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;
    MappedFile(MappedFile&& other) noexcept;
    MappedFile& operator=(MappedFile&& other) noexcept;

    std::string_view view() const noexcept;

private:
    void release() noexcept;

    void* data_ = nullptr;
    std::size_t size_ = 0;
};
}  // namespace nm
