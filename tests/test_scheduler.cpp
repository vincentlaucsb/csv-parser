#include "shared/explicit_error_helpers.hpp"
#include <atomic>
#include <new>

using namespace csv;

namespace {
    std::atomic<size_t> allocations{0};

    const std::string& scheduler_input() {
        static csv_test::GeneratedFile file("tests/data/fake_data/scheduler.csv");
        return file.path([](std::ostream& out) {
            out << "id,value,note\n";
            for (size_t i = 0; i < csv_test::explicit_errors::large_row_count; ++i)
                out << i << ',' << 3 * i + 7 << ",\"line,with a comma\"\n";
        });
    }
}

// Count attempts, including any transient coordinator freed before open
// returns. Ordinary CSV allocations and test framework work are unrelated.
void* internals::CSVReadScheduler::BackgroundCoordinator::operator new(std::size_t size) {
    allocations.fetch_add(1, std::memory_order_relaxed);
    return ::operator new(size);
}

void internals::CSVReadScheduler::BackgroundCoordinator::operator delete(void* pointer) noexcept {
    ::operator delete(pointer);
}

TEST_CASE("Only background readers allocate a coordinator, once per reader", "[scheduler][allocation]") {
    const unsigned workers = GENERATE(0u, 1u, 2u);
    const bool background = workers != 0;
    const auto& path = scheduler_input();
    CSVError error;
    CSVFormat format;
    format.threading(background).speculative_parallel_threads(background ? workers : 2)
        .speculative_parallel_min_bytes(0);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, error));
    const size_t expected = allocations.load() + (background ? 1 : 0);

    auto check = [&](CSVReader& opened) {
        CHECK(allocations.load() == expected);
        CSVReader reader(std::move(opened));
        CHECK(reader.parse_worker_count() == (background ? workers : 1u));
        size_t id = 0;
        size_t value = 0;
        auto binding = reader.try_bind_columns(error, column("id", id), column("value", value));
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 0);
        CHECK(value == 7);

        CSVRow row;
        REQUIRE(reader.try_has_next_row(error));
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.try_field(0, error).get_sv() == "1");
        std::vector<CSVRow> rows;
        REQUIRE(reader.try_read_chunk(rows, 50000, error));
        REQUIRE(rows.size() == 50000);
        CHECK(rows.back().try_field(0, error).get_sv() == "50001");

        opened = std::move(reader);
        size_t next = 50002;
        REQUIRE_FALSE(opened.for_each_row([&](CSVRowView view) {
            if (view[0] != std::to_string(next) || view[2] != "line,with a comma")
                FAIL("Unexpected callback at row " << next);
            ++next;
        }));
        CHECK(next == csv_test::explicit_errors::large_row_count);
        CHECK(opened.n_rows() == next);
        CHECK((opened.speculative_diagnostics().chunks > 0) == (workers == 2));
    };

    SECTION("Mapped file") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        check(*reader);
    }
    SECTION("Stream") {
        std::ifstream stream(path, std::ios::binary);
        auto reader = CSVReader::try_open(stream, error, format);
        REQUIRE(reader);
        check(*reader);
    }
    CHECK(allocations.load() == expected);
}

TEST_CASE("Move assignment replaces a primed reader across scheduling modes", "[scheduler][allocation][move]") {
    const auto& path = scheduler_input();
    CSVFormat background, local;
    background.threading(true).speculative_parallel_threads(1);
    local.threading(false);
    CSVError error;
    const size_t expected = allocations.load() + 1;
    auto check = [&](CSVReader& source, CSVReader& destination) {
        CSVRow row;
        REQUIRE(source.try_read_row(row, error));
        REQUIRE(destination.try_has_next_row(error));
        const bool threaded = source.get_format().is_threading_enabled();
        destination = std::move(source);
        CHECK(destination.get_format().is_threading_enabled() == threaded);
        REQUIRE(destination.try_read_row(row, error));
        CHECK(row.try_field(0, error).get_sv() == "1");
        std::vector<CSVRow> rows;
        while (destination.try_read_chunk(rows, 4096, error)) {}
        REQUIRE_FALSE(error);
        CHECK(destination.n_rows() == csv_test::explicit_errors::large_row_count);
    };

    std::ifstream stream(path, std::ios::binary);
    auto mapped = CSVReader::try_open(path, error, background);
    REQUIRE(mapped);
    auto serial = CSVReader::try_open(stream, error, local);
    REQUIRE(serial);
    SECTION("Background mapped file replaces a synchronous stream") { check(*mapped, *serial); }
    SECTION("Synchronous stream replaces a background mapped file") { check(*serial, *mapped); }
    CHECK(allocations.load() == expected);
}
