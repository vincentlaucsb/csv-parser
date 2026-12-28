#include <csv_document.hpp>
#include <emscripten/bind.h>
#include <emscripten/em_js.h>
#include <emscripten/emscripten.h>
#include <cstdint>
#include <cstdio>

namespace {
    using Frame = csv::Document;
    using emscripten::val;
    using csv::CSVError;

    // One isolated MEMFS and one document per module instance. A pending
    // output has its own index until the caller acknowledges persistence.
    std::unique_ptr<Frame> frame, pending;
    const char* source = "/input.csv";
    const char* output = "/output.csv";

    std::string open_frame(int delimiter, int quote, bool header) {
        csv::CSVFormat format;
        CSVError error;
        format.header_row(header ? 0 : -1);
        if (!format.try_quote(static_cast<char>(quote), error) ||
            !format.try_delimiter(static_cast<char>(delimiter), error)) return error.message();
        frame = Frame::try_create(source, error, format);
        return error.message();
    }

    // Decode a page in one crossing while all the field buffers are live.
    // Byte lengths preserve embedded NULs and a BOM inside a field.
    EM_JS_DEPS(quail_editor, "$Emval");
    EM_JS(emscripten::EM_VAL, decode_page, (const uint32_t* data, size_t count), {
        const decode = new TextDecoder('utf-8', {ignoreBOM: true});
        const rows = new Array(count);
        let i = data >>> 2;
        for (let r = 0; r < count; ++r) {
            const row = rows[r] = new Array(HEAPU32[i++]);
            for (let c = 0; c < row.length; ++c) {
                const start = HEAPU32[i++];
                const size = HEAPU32[i++];
                row[c] = size ? decode.decode(HEAPU8.subarray(start, start + size)) : "";
            }
        }
        return Emval.toHandle(rows);
    });

    val read_rows(size_t offset, size_t count) {
        CSVError error;
        const auto page = frame->try_read_rows(offset, count, error);
        if (error) return val(error.message());
        std::vector<uint32_t> spans;
        for (const auto& row : page) {
            spans.push_back(row.size());
            for (size_t i = 0; i < row.size(); ++i) {
                const auto field = row.try_field(i, error);
                if (error) return val(error.message());
                const auto text = field.get_sv();
                spans.push_back(reinterpret_cast<uintptr_t>(text.data()));
                spans.push_back(text.size());
            }
        }
        return val::take_ownership(decode_page(spans.data(), page.size()));
    }

    val count_rows() {
        CSVError error;
        const auto count = frame->try_n_rows(error);
        return error ? val(error.message()) : val(count);
    }

    std::string advance(size_t count) {
        CSVError error;
        frame->try_advance(count, error);
        return error.message();
    }

    std::string insert_row(size_t index, const val& cells) {
        CSVError error;
        frame->try_insert_row(index, emscripten::vecFromJSArray<std::string>(cells), error);
        return error.message();
    }

    std::string insert_column(size_t index, const std::string& name, const std::string& value) {
        CSVError error;
        frame->try_insert_column(index, name, value, error);
        return error.message();
    }

    template<auto Method, typename... Args>
    std::string edit(Args... args) {
        CSVError error;
        ((*frame).*Method)(std::move(args)..., error);
        return error.message();
    }

    // Only the opt-in save suspends. Give timers and worker messages a
    // chance to read a JS snapshot without reentering a suspended WASM call.
    EM_JS(bool, report_progress, (int stage, size_t done, size_t total), {
        return Module['saveCheckpoint'](stage, done >>> 0, total >>> 0);
    });

    std::string prepare(bool asynchronous) {
        CSVError error;
        csv::SaveObserver progress;
        if (asynchronous) {
            progress = [](csv::SaveStage stage, size_t done, size_t total) {
                if (report_progress(static_cast<int>(stage), done, total)) emscripten_sleep(0);
            };
        }
        pending = frame->try_write_and_open(output, error, progress);
        if (!pending) std::remove(output);
        return error.message();
    }

    std::string serialize() {
        CSVError error;
        frame->try_write("/snapshot.csv", error);
        if (error) std::remove("/snapshot.csv");
        return error.message();
    }

    void finish(bool commit) {
        if (!pending) return;
        if (commit) {
            frame = std::move(pending);
            std::swap(source, output);
        } else {
            pending.reset();
        }
        std::remove(output);
    }

    void close_frame() {
        finish(false);
        frame.reset();
        std::remove(source);
    }

    EMSCRIPTEN_BINDINGS(quail_editor) {
        using emscripten::function;
        function("openFrame", &open_frame);
        function("columns", +[] { return val::array(frame->columns()); });
        function("availableRows", +[] { return frame->available_rows(); });
        function("indexedBytes", +[] { return frame->indexed_bytes(); });
        function("sourceBytes", +[] { return frame->source_bytes(); });
        function("complete", +[] { return frame->complete(); });
        function("advance", &advance);
        function("countRows", &count_rows);
        function("readRows", &read_rows);
        function("setCell", &edit<&Frame::try_set_cell, size_t, size_t, std::string>);
        function("insertRow", &insert_row);
        function("deleteRow", &edit<&Frame::try_erase_row, size_t>);
        function("moveRow", &edit<&Frame::try_move_row, size_t, size_t>);
        function("swapRows", &edit<&Frame::try_swap_rows, size_t, size_t>);
        function("insertColumn", &insert_column);
        function("renameColumn", &edit<&Frame::try_rename_column, size_t, std::string>);
        function("deleteColumn", &edit<&Frame::try_erase_column, size_t>);
        function("prepare", &prepare);
        function("serialize", &serialize);
        function("outputPath", +[] { return std::string(output); });
        function("finish", &finish);
        function("closeFrame", &close_frame);
    }
}
