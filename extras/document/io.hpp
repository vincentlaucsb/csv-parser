#pragma once

#include <cstddef>
#include <cstdio>
#include <memory>
#include <string>

namespace csv {
namespace internals {
namespace indexed {
    struct FileCloser {
        void operator()(std::FILE* file) const noexcept { std::fclose(file); }
    };
    using File = std::unique_ptr<std::FILE, FileCloser>;

    File open_source(const std::string& path);
    File create_output(const std::string& path);
    bool seek(std::FILE* file, size_t offset);
}
}
}
