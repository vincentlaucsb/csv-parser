#pragma once

#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

// The C headers use the C99 restrict keyword.
#define restrict
extern "C" {
#include <zsv.h>
}
#undef restrict

namespace csv_bench {
    inline std::string_view zsv_cell_view(zsv_parser parser, std::size_t index) {
        const auto cell = zsv_get_cell(parser, index);
        return {reinterpret_cast<const char*>(cell.str), cell.len};
    }

    template<class Context>
    void read_zsv(const std::string& path, Context& input, void (*header)(void*)) {
        std::FILE* stream = nullptr;
#if defined(_MSC_VER)
        fopen_s(&stream, path.c_str(), "rb");
#else
        stream = std::fopen(path.c_str(), "rb");
#endif
        std::unique_ptr<std::FILE, decltype(&std::fclose)> file(stream, std::fclose);
        if (!file) {
            throw std::runtime_error("Could not open libzsv input: " + path);
        }

        zsv_opts options{};
        // libzsv v1.4.4 keeps ZSV_MODE_COMPAT private. Force it even in a
        // build that defaults to the fast engine.
        constexpr unsigned char zsv_compat_engine = 255;
        options.scan_engine = zsv_compat_engine;
        options.stream = file.get();
        // Keep FILE I/O in this executable when libzsv is supplied by a DLL.
        options.read = [](void* buffer, size_t size, size_t count, void* stream) {
            return std::fread(buffer, size, count, static_cast<std::FILE*>(stream));
        };
        options.ctx = &input;
        options.row_handler = header;
        std::unique_ptr<zsv_scanner, decltype(&zsv_delete)> parser(zsv_new(&options), zsv_delete);
        if (!parser) {
            throw std::runtime_error("Could not initialize libzsv.");
        }
        input.parser = parser.get();
        zsv_status status;
        while ((status = zsv_parse_more(input.parser)) == zsv_status_ok) {
        }
        if (status == zsv_status_no_more_input && !std::ferror(file.get())) {
            status = zsv_finish(input.parser);
        }
        if (input.error) {
            std::rethrow_exception(input.error);
        }
        if (status != zsv_status_ok) {
            throw std::runtime_error("libzsv could not parse input: " + std::to_string(status));
        }
    }
}
