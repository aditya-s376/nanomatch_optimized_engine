#include "io/mapped_file.h"

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nm {
namespace {
std::runtime_error system_error(const std::string& operation, int error) {
    return std::runtime_error(operation + ": " + std::strerror(error));
}
}  // namespace

MappedFile::MappedFile(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd == -1) {
        const int error = errno;
        throw system_error("open " + path, error);
    }

    void* mapping = MAP_FAILED;
    std::size_t mapped_size = 0;
    try {
        struct stat info {};
        if (::fstat(fd, &info) == -1) {
            const int error = errno;
            throw system_error("fstat " + path, error);
        }
        if (info.st_size < 0 ||
            static_cast<std::uintmax_t>(info.st_size) > std::numeric_limits<std::size_t>::max()) {
            throw std::runtime_error("invalid file size for " + path);
        }
        mapped_size = static_cast<std::size_t>(info.st_size);

        if (mapped_size > 0) {
            mapping = ::mmap(nullptr, mapped_size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (mapping == MAP_FAILED) {
                const int error = errno;
                throw system_error("mmap " + path, error);
            }
            if (mapping == nullptr) {
                ::munmap(mapping, mapped_size);
                mapping = MAP_FAILED;
                throw std::runtime_error("mmap " + path + " returned a null address");
            }
            if (::madvise(mapping, mapped_size, MADV_SEQUENTIAL) == -1) {
                const int error = errno;
                throw system_error("madvise " + path, error);
            }
        }

        if (::close(fd) == -1) {
            const int error = errno;
            fd = -1;
            throw system_error("close " + path, error);
        }
        fd = -1;
        data_ = mapping == MAP_FAILED ? nullptr : mapping;
        size_ = mapped_size;
    } catch (...) {
        if (mapping != MAP_FAILED) {
            ::munmap(mapping, mapped_size);
        }
        if (fd != -1) {
            ::close(fd);
        }
        throw;
    }
}

MappedFile::~MappedFile() {
    release();
}

MappedFile::MappedFile(MappedFile&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)) {}

MappedFile& MappedFile::operator=(MappedFile&& other) noexcept {
    if (this != &other) {
        release();
        data_ = std::exchange(other.data_, nullptr);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

std::string_view MappedFile::view() const noexcept {
    if (size_ == 0) {
        return {};
    }
    return {static_cast<const char*>(data_), size_};
}

void MappedFile::release() noexcept {
    if (data_ != nullptr) {
        ::munmap(data_, size_);
        data_ = nullptr;
        size_ = 0;
    }
}
}  // namespace nm
