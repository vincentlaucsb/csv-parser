/** @file
 *  @brief Defines functionality needed for basic CSV parsing
 */

#pragma once

#include "common.hpp"

#include <algorithm>
#include <deque>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#ifdef CSV_HAS_CXX17
#include <optional>
#endif
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#include "csv_exceptions.hpp"
#include "csv_binding.hpp"
#include "reader_queue.hpp"
#include "data_type.hpp"
#include "csv_format.hpp"
#include "parser/mmap.hpp"
#include "parser/scheduler.hpp"
#include "parser/stream.hpp"

/** The all encompassing namespace */
namespace csv {
#if CSV_EXCEPTIONS_ENABLED
    namespace internals {
        template<class Reserve>
        inline void reserve_initial_records(size_t hint, size_t max_size, Reserve&& reserve) {
            if (!hint || hint > max_size) return;
            try {
                std::forward<Reserve>(reserve)(hint);
            } catch (const std::bad_alloc&) {
                // A short first sample can overestimate the final allocation.
                // Let normal vector growth report any actual allocation failure.
            }
        }
    }
#endif

    /** @class CSVReader
     *  @brief Main class for parsing CSVs from files and in-memory sources
     *
     *  All rows are compared to the column names for length consistency
     *  - By default, rows that are too short or too long are dropped
     *  - Custom behavior can be defined by overriding bad_row_handler in a subclass
     *
     *  **Streaming semantics:** CSVReader is a single-pass streaming reader.
     *  read_row(), read_chunk(), for_each_row() and iteration share one cursor.
     *  Each operation consumes the rows it delivers. The next operation starts
     *  at the next unread record. has_next_row()/try_has_next_row() can check for a
     *  logical next row without consuming it, but there is no rewind or seek.
     *
    *  **Ownership and sharing:** CSVReader is non-copyable and move-enabled. It manages
    *  live parsing state (worker thread, internal queue, and optional owned stream), so
    *  ownership transfer should be explicit. To share or transfer a reader, wrap it in a
    *  `std::unique_ptr<CSVReader>`:
     *  @code{.cpp}
     *  auto reader = std::make_unique<csv::CSVReader>("data.csv");
     *  process(std::move(reader));   // transfer ownership
     *  @endcode
     */
    class CSVReader {
        template<class> friend class internals::RowVisitor;
        template<class Record>
        using CanCollectRecord = std::integral_constant<bool,
            std::is_default_constructible<Record>::value &&
            (std::is_move_constructible<Record>::value || std::is_copy_constructible<Record>::value)>;

    public:
        /**
         * An input iterator capable of handling large files.
         * @note Created by CSVReader::begin() and CSVReader::end(), and by rows().
         *
         * @par Iterating over a file
         * @snippet tests/test_csv_iterator.cpp CSVReader Iterator 1
         *
         * @par Using with `<algorithm>` library
         * @snippet tests/test_csv_iterator.cpp CSVReader Iterator 2
         * 
         * @note This iterator is `std::input_iterator_tag` (single-pass) by design.
         *       Algorithms requiring ForwardIterator are not safe to use directly on it.
         *       Copy to `std::vector<CSVRow>` first when random-access algorithms are needed.
         *       See `include/internal/ARCHITECTURE.md` § "CSVReader::iterator is single-pass by design"
         *       for the full rationale.
         */
#if CSV_EXCEPTIONS_ENABLED
        template<class T>
        class row_iterator {
        public:
#ifndef DOXYGEN_SHOULD_SKIP_THIS
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using pointer = T*;
            using reference = T&;
            using iterator_category = std::input_iterator_tag;
#endif

            row_iterator() = default;
            row_iterator(CSVReader* reader) : daddy(reader) {}
            row_iterator(CSVReader* reader, T&& row)
                : daddy(reader), row_(std::move_if_noexcept(row)) {}

            CSV_CONST_OVERLOAD(
            /** Access the cached row. Advancing the iterator invalidates the reference. */
            CONSTEXPR_14 reference operator*(), { return row_; })
            CSV_CONST_OVERLOAD(CSV_FORCE_INLINE pointer operator->(), { return std::addressof(row_); })

            /** Advance to the next row, fetching it from the reader as needed. */
            CSV_FORCE_INLINE row_iterator& operator++() {
                if (!daddy->read_row(row_))
                    daddy = nullptr;
                return *this;
            }

            /** Advance while returning a copy of the iterator and its previous row.
             *  A previous row's borrowed text remains valid through this advance.
             */
            row_iterator operator++(int) {
                auto previous = *this;
                if (internals::supports_record_read<T>() && daddy->record_views_) {
                    auto& retain = daddy->record_views_->retain_previous;
                    struct ResetRetention {
                        bool& retain;
                        ~ResetRetention() { retain = false; }
                    } reset{retain};
                    retain = true;
                    ++*this;
                } else {
                    ++*this;
                }
                return previous;
            }

            CONSTEXPR bool operator==(const row_iterator& other) const noexcept {
                return daddy == other.daddy;
            }

            CONSTEXPR bool operator!=(const row_iterator& other) const noexcept { return !operator==(other); }
        private:
            CSVReader* daddy = nullptr;
            mutable T row_{};
        };

        using iterator = row_iterator<CSVRow>;

        /** Single-pass range borrowing a reader and consuming its rows. */
        template<class T>
        class row_range {
        public:
            explicit row_range(CSVReader& reader) noexcept : reader_(&reader) {}

            row_iterator<T> begin() const {
                row_iterator<T> first(reader_);
                ++first;
                return first;
            }

            row_iterator<T> end() const noexcept(std::is_nothrow_default_constructible<T>::value) {
                return {};
            }

        private:
            CSVReader* reader_;
        };
#endif

        /** @name Constructors
         *  Constructors for iterating over large files and parsing in-memory sources.
         */
         ///@{
        /** @brief Construct CSVReader from filename.
         * 
         * Native builds use CODE PATH 1 of 2: MmapParser with mio for maximum performance.
         * Emscripten builds fall back to the stream-based implementation because mmap is unavailable.
         *
         * During construction, parser installation performs an initial synchronous metadata
         * read so delimiter and header information are resolved before user reads begin.
         *
         * @note On native builds, bugs can exist in this path independently of the stream path.
         * @note When writing tests that validate I/O behavior, test both filename and stream constructors.
         * @see StreamParser for the stream-based alternative.
         */
        /** Open a reader, returning null on initialization failure.
         *  A borrowed stream must outlive the reader and any pending worker.
         *  In a no-exceptions build it must have a non-throwing exception mask.
         */
        static std::unique_ptr<CSVReader> try_open(
            csv::string_view filename, CSVError& error,
            const CSVFormat& format = CSVFormat::guess_csv());

        template<typename TStream,
            csv::enable_if_t<std::is_base_of<std::istream, TStream>::value, int> = 0>
        static std::unique_ptr<CSVReader> try_open(
            TStream& source, CSVError& error,
            const CSVFormat& format = CSVFormat::guess_csv()) {
            error.clear();
            std::unique_ptr<CSVReader> reader(new CSVReader());
            reader->init_from_stream(source, format);
            error = reader->error_;
            return error ? nullptr : std::move(reader);
        }

        static std::unique_ptr<CSVReader> try_open(
            std::unique_ptr<std::istream> source, CSVError& error,
            const CSVFormat& format = CSVFormat::guess_csv());

#ifdef CSV_HAS_STD_EXPECTED
        template<typename Source>
        static std::expected<std::unique_ptr<CSVReader>, CSVError> try_open(
            Source&& source, const CSVFormat& format = CSVFormat::guess_csv()) {
            CSVError error;
            auto reader = try_open(std::forward<Source>(source), error, format);
            if (error) return std::unexpected(std::move(error));
            return reader;
        }
#endif

#if CSV_EXCEPTIONS_ENABLED
        CSVReader(csv::string_view filename, const CSVFormat& format = CSVFormat::guess_csv()) {
            open_file(filename, format);
            internals::throw_error(error_);
        }

        /** @brief Construct CSVReader from std::istream
         * 
         * Uses StreamParser. On native builds this is CODE PATH 2 of 2 and remains independent
         * from the filename-based mmap path. On Emscripten, the filename constructor also funnels
         * through this implementation.
         *
         *  @tparam TStream An input stream deriving from `std::istream`
         *  @note Delimiter/header guessing is still available by default via CSVFormat::guess_csv().
         *        For deterministic parsing of known dialects, pass an explicit CSVFormat.
         *  @note On native builds, tests that validate I/O behavior should cover both constructors
         *  @see MmapParser for the memory-mapped alternative
         */
        template<typename TStream,
            csv::enable_if_t<std::is_base_of<std::istream, TStream>::value, int> = 0>
        CSVReader(TStream& source, const CSVFormat& format = CSVFormat::guess_csv()) {
            init_from_stream(source, format);
            internals::throw_error(error_);
        }

        /** @brief Construct CSVReader from an owned std::istream
         *
         *  This is an opt-in safety switch for stream lifetime management.
         *  CSVReader takes ownership and guarantees the stream outlives parsing.
         */
        CSVReader(std::unique_ptr<std::istream> source,
            const CSVFormat& format = CSVFormat::guess_csv()) {
            owned_stream = std::move(source);
            if (!owned_stream)
                internals::throw_null_stream();
            init_from_stream(*owned_stream, format);
            internals::throw_error(error_);
        }
#endif
        ///@}

        CSVReader(const CSVReader&) = delete;             ///< Not copyable
        CSVReader& operator=(const CSVReader&) = delete;  ///< Not copyable

        /** Move constructor.
         *
         * Required so C++11 builds can return CSVReader by value from helpers like
         * csv::parse()/csv::parse_unsafe(), where copy elision is not guaranteed.
         *
         * Any active read scheduler on the source is joined before moving parser state to
         * avoid a thread continuing to run against the source object's address.
         */
        CSVReader(CSVReader&& other) noexcept {
            other.read_scheduler_.shutdown();
            this->move_state_from(other);
        }

        /** Move assignment.
         *
         * Joins active workers on both sides before transferring parser state.
         */
        CSVReader& operator=(CSVReader&& other) noexcept {
            if (this == &other) {
                return *this;
            }

            this->read_scheduler_.join();
            other.read_scheduler_.shutdown();
            this->move_state_from(other);

            return *this;
        }

        ~CSVReader() {
            this->read_scheduler_.join();
        }

        /** @name Retrieving CSV Rows */
        ///@{
        /** Retrieve the next CSV row, returning `true` while more rows are available.
         *
         * This is the lowest-level row-consumption API on `CSVReader`. Each successful
         * call overwrites `row` with the next parsed record in stream order.
         *
         * @returns `true` if a row was produced, `false` after end-of-stream is reached.
         *
         * @note This permanently consumes rows from the stream.
         *
         * @par Performance Notes
         * - Automatic CSVRow reads normally request 5,000,000 bytes per worker
         *   and can use 10,000,000 per worker for a long record or to read
         *   an entire file in a single window.
         *   Setting `CSVFormat::chunk_size()` fixes the total window size.
         * - For field-access performance details, read the documentation for
         *   `CSVRow` and `CSVField`.
         *
         * **Example:**
         * \snippet tests/test_read_csv_file.cpp CSVField Example
         */
#if CSV_EXCEPTIONS_ENABLED
        bool read_row(CSVRow &row);
#endif
        /** Retrieve a row, distinguishing EOF (false, no error) from failure.
         *  A failure is terminal. Successfully consumed rows are not rolled back.
         */
        bool try_read_row(CSVRow& row, CSVError& error);

        /** Check whether a logical next row is available without consuming it.
         *
         * This may read from the source and block while parsing completes. Rows
         * excluded by the active variable-column policy may be discarded while
         * searching for the next row that a consumption API would return.
         *
         * @returns `true` if the next call to a row-consumption API can produce a
         *          row, or `false` after ordinary exhaustion.
         *
         * @note This reader remains a single-consumer object. Do not call this
         *       concurrently with other reader operations.
         */
#if CSV_EXCEPTIONS_ENABLED
        bool has_next_row();
#endif
        /** Check for a logical next row, distinguishing exhaustion from failure.
         *  This has the same blocking, filtering, and non-consumption semantics
         *  as has_next_row(). Returns false with a clear error at ordinary exhaustion.
         */
        bool try_has_next_row(CSVError& error);

        /** Bind destinations in order, or select source positions and names with column().
         *  Named bindings use the resolved header, including its case policy. Physical
         *  indices are zero-based. The destinations must outlive reads into the binding.
         */
        template<class... Args>
        internals::binding_for<Args...> try_bind_columns(CSVError& error, Args&&... args) const {
            internals::binding_for<Args...> result;
            result.configure(col_names, n_cols, error, std::forward<Args>(args)...);
            return result;
        }

#if CSV_EXCEPTIONS_ENABLED
        template<class... Args>
        internals::binding_for<Args...> bind_columns(Args&&... args) const {
            return internals::checked_call([&](CSVError& error) {
                return try_bind_columns(error, std::forward<Args>(args)...);
            });
        }
#endif

#ifdef CSV_HAS_REFLECTION
        /** Bind public data members by name, applying any member-specific header overrides.
         *
         *  Pass `ForcePrivate = true` to bind non-public members of a record the
         *  caller does not own and cannot annotate `[[=csv::Reflectable]]`. This is
         *  the per-call equivalent of the `CSV_ALLOW_PRIVATE` build macro, scoped to
         *  one binding instead of the whole translation unit. Use it only for types
         *  whose representation you understand; it bypasses the record's access control.
         */
        template<bool ForcePrivate = false, class Record, class... Renames>
        auto try_bind_record(CSVError& error, Record& record, const Renames&... renames) const {
            return internals::bind_reflected_columns<ForcePrivate>(*this, error, record, renames...);
        }
#if CSV_EXCEPTIONS_ENABLED
        template<bool ForcePrivate = false, class Record, class... Renames>
        auto bind_record(Record& record, const Renames&... renames) const {
            return internals::checked_call([&](CSVError& error) {
                return try_bind_record<ForcePrivate>(error, record, renames...);
            });
        }
#endif

        /** Consume the next row into `record`, forcing access to non-public members.
         *
         *  The per-call override for reading a reflected record whose fields are
         *  private and which you cannot annotate (for example a third-party type).
         *  Equivalent to try_read_row() otherwise. Fails to compile if `Record` is
         *  not a reflected record (a record_traits or factory type ignores this).
         */
        template<class Record>
        bool try_read_row_forced(Record& record, CSVError& error) {
            static_assert(internals::supports_record_read<Record, true>(),
                "try_read_row_forced requires a reflected record (no record_traits or factory).");
            auto* binding = record_binding_for<Record, false, true>(error);
            return binding && binding->read(*this, std::addressof(record), error);
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Consume the next row into `record`, forcing access to non-public members. */
        template<class Record>
        bool read_row_forced(Record& record) {
            return internals::checked_call([&](CSVError& error) { return try_read_row_forced(record, error); });
        }

        /** Read a batch of reflected records, forcing access to non-public members.
         *  A zero row count clears the output and throws std::invalid_argument.
         */
        template<class Record>
        bool read_chunk_forced(std::vector<Record>& out, size_t max_rows) {
            return internals::checked_call([&](CSVError& error) {
                return try_read_chunk_forced(out, max_rows, error);
            });
        }

        /** Drain remaining reflected records, forcing access to non-public members. */
        template<class Record>
        std::vector<Record> deserialize_forced() {
            std::vector<Record> out;
            read_chunk_forced(out, (std::numeric_limits<size_t>::max)());
            return out;
        }
#endif

        /** Read a batch of reflected records, forcing access to non-public members. */
        template<class Record>
        bool try_read_chunk_forced(std::vector<Record>& out, size_t max_rows, CSVError& error) {
            static_assert(internals::supports_record_read<Record, true>(),
                "try_read_chunk_forced requires a reflected record (no record_traits or factory).");
            return read_mapped_chunk<true>(out, max_rows, error);
        }
#endif

        /** Consume one record. A CSV conversion or width error preserves all destinations.
         *  Error context numbers data records from one and physical columns from zero.
         */
        template<class... T>
        bool try_read_row(CSVBinding<T...>& binding, CSVError& error) {
            if (!binding.matches(col_names))
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "This column binding does not belong to the reader.");
            return try_read_binding(binding, error, [&binding](typename CSVBinding<T...>::Record& row) {
                binding.publish_values(row, &binding.published_, nullptr, binding.destinations_);
            });
        }

#if CSV_EXCEPTIONS_ENABLED
        template<class... T>
        bool read_row(CSVBinding<T...>& binding) {
            return internals::checked_call([&](CSVError& error) { return try_read_row(binding, error); });
        }

        /** Consume the next row into the mapped members of `record`. */
        template<class Record, csv::enable_if_t<internals::supports_record_read<Record>(), int> = 0>
        bool read_row(Record& record) {
            return internals::checked_call([&](CSVError& error) { return try_read_row(record, error); });
        }
#endif

        /** Consume the next row into the mapped members of `record`.
         *
         *  Specialize csv::record_traits to map members. With C++26 reflection
         *  enabled, a record without a specialization maps its direct data members
         *  by name. All of those members must be writable public fields of supported
         *  types. Returns false with a clear error at ordinary EOF.
         *  Failure and EOF preserve the destination. String views published by
         *  this overload stay valid until the next successful direct record read
         *  from this reader or until its state is destroyed.
         */
        template<class Record, csv::enable_if_t<internals::supports_record_read<Record>(), int> = 0>
        bool try_read_row(Record& record, CSVError& error) {
            auto* binding = record_binding_for<Record>(error);
            return binding && binding->read(*this, std::addressof(record), error);
        }

        /** Consume the next row and assign `record` from its static factory.
         *
         *  Selected when `Record` declares `static Record from_csv_row(const CSVRow&)`
         *  and is move- or copy-assignable. For immutable records (e.g. with const
         *  members) use try_read_record() or the batch APIs, which construct in place.
         *  Failure and EOF preserve `record`.
         */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>() &&
            (std::is_move_assignable<Record>::value || std::is_copy_assignable<Record>::value),
            int> = 0>
        bool try_read_row(Record& record, CSVError& error) {
            CSVRow row;
            if (!try_read_row(row, error)) return false;
            record = Record::from_csv_row(row);
            return true;
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Consume the next row and assign `record` from its static factory. */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>() &&
            (std::is_move_assignable<Record>::value || std::is_copy_assignable<Record>::value),
            int> = 0>
        bool read_row(Record& record) {
            return internals::checked_call([&](CSVError& error) { return try_read_row(record, error); });
        }
#endif

#ifdef CSV_HAS_CXX17
        /** Consume one row and construct a factory record, or std::nullopt at EOF.
         *
         *  Works for immutable factory records (const members, no default ctor)
         *  because it constructs rather than assigns, and never invokes the factory
         *  on an unread row. Returns std::nullopt at ordinary EOF and on failure;
         *  inspect `error` to distinguish the two.
         *
         *  @note Requires C++17 or later.
         */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>(), int> = 0>
        std::optional<Record> try_read_record(CSVError& error) {
            CSVRow row;
            if (!try_read_row(row, error)) return std::nullopt;
            return Record::from_csv_row(row);
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Consume one row and construct a factory record, or std::nullopt at EOF.
         *  Throws on a CSV error; returns std::nullopt only at ordinary EOF.
         */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>(), int> = 0>
        std::optional<Record> read_record() {
            return internals::checked_call([&](CSVError& error) { return try_read_record<Record>(error); });
        }
#endif
#endif

        /** Clear `out` and call the factory in input order for up to `max_rows`
         *  records. A CSV error returns false and leaves earlier records in `out`.
         *  If the factory throws, its exception propagates and the row it
         *  received counts as consumed. Earlier results remain in `out` and
         *  the next read starts at the following row.
         */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>(), int> = 0>
        bool try_read_chunk(std::vector<Record>& out, size_t max_rows, CSVError& error) {
            return read_ordinary_chunk(out, max_rows, error, [](size_t) {},
                [&out](CSVRow&& row) { out.push_back(Record::from_csv_row(row)); });
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Build a batch in input order. The first CSV or factory error throws,
         *  keeping the records already constructed in `out`.
         */
        template<class Record, csv::enable_if_t<internals::uses_record_factory<Record>(), int> = 0>
        bool read_chunk(std::vector<Record>& out, size_t max_rows) {
            if (max_rows == 0) { out.clear(); return false; }
            return internals::checked_call([&](CSVError& error) { return try_read_chunk(out, max_rows, error); });
        }

        /** Read every remaining row into a vector of `Record`, choosing the applicable path.
         *
         *  Works for reflected/record_traits records and for factory records alike.
         *  Equivalent to draining the reader; see the std::vector conversion operator.
         */
        template<class Record, csv::enable_if_t<internals::supports_record_read<Record>() ||
            internals::uses_record_factory<Record>(), int> = 0>
        std::vector<Record> deserialize() {
            std::vector<Record> out;
            read_chunk(out, (std::numeric_limits<size_t>::max)());
            return out;
        }
#endif

        /** Read up to `max_rows` rows into a caller-owned batch buffer.
         *
         * This is the easiest way to process a CSV in bounded batches without
         * materializing the entire file. Each call clears `out`, then appends up
         * to `max_rows` newly parsed rows in stream order.
         *
         * @returns `true` if this call produced any rows. Returns `false` only
         *          after end-of-stream is reached and no rows were produced.
         *          A final partial chunk still returns `true`.
         *
         * @param[out] out Destination batch buffer. Existing contents are discarded.
         * @param[in] max_rows Maximum number of rows to place into `out`.
         *
         * @note Like read_row(), this permanently consumes rows from the stream.
         *
         * **Example:**
         * \snippet tests/test_read_csv_file.cpp CSVReader read_chunk Example
         */
#if CSV_EXCEPTIONS_ENABLED
        bool read_chunk(std::vector<CSVRow>& out, size_t max_rows);

        /** Read a batch of mapped records. Throws on a CSV error and leaves the accepted prefix. */
        template<class Record, csv::enable_if_t<internals::supports_record_read<Record>(), int> = 0>
        bool read_chunk(std::vector<Record>& out, size_t max_rows) {
            if (max_rows == 0) { out.clear(); return false; }
            return internals::checked_call([&](CSVError& error) { return try_read_chunk(out, max_rows, error); });
        }

        /** Collect remaining CSVRow objects or mapped records in input order.
         *  CSVRow keeps its input storage alive. Mapped records require owning
         *  text and must be default-constructible and movable or copyable.
         *  As with read_chunk(), a failed read throws and does not rewind the
         *  reader. At EOF the result is empty.
         */
        template<class Record, csv::enable_if_t<std::is_same<Record, CSVRow>::value ||
            internals::supports_record_read<Record>() ||
            internals::uses_record_factory<Record>(), int> = 0,
            csv::enable_if_t<CanCollectRecord<Record>::value, int> = 0>
        explicit operator std::vector<Record>() {
            std::vector<Record> out;
            if (parser && !error_ && physical_record_ == 0) {
                // Even non-consuming lookahead can have started a worker.
                read_scheduler_.join();
                const size_t hint = parser->record_capacity_hint(
                    sizeof(Record), !std::is_same<Record, CSVRow>::value);
                internals::reserve_initial_records(hint, out.max_size(),
                    [&out](size_t capacity) { out.reserve(capacity); });
            }
            // A result too large for the vector must fail instead of returning a prefix.
            read_chunk(out, (std::numeric_limits<size_t>::max)());
            return out;
        }

        /** Read the first available row and return an iterator positioned on it. */
        iterator begin();

        /** Return the past-the-end iterator. */
        CSV_CONST iterator end() const noexcept;

        /** Consume rows as `T` through a single-pass range. The reader must outlive
         *  the range and its iterators. Conversion follows the corresponding
         *  read_row() overload. `T` must be default-constructible and copyable.
         *  In `*it++`, borrowed text refers to the previous record and remains valid
         *  until the next successful direct record read or until reader state is destroyed.
         */
        template<class T = CSVRow>
        row_range<T> rows() & noexcept { return row_range<T>(*this); }
#endif
        /** Clear out and read a batch. Failure may leave a successfully consumed prefix.
         *  max_rows must be nonzero. Inspect error even when out contains rows.
         */
        bool try_read_chunk(std::vector<CSVRow>& out, size_t max_rows, CSVError& error);

        /** Clear `out` and read up to `max_rows` mapped records in stream order.
         *  Each record starts value-initialized. The record must be default-constructible
         *  and movable or copyable. Use owning strings for mapped text in a batch.
         *  A mapping to a borrowed string view is rejected before consuming rows.
         *  `max_rows` must be nonzero. Pass the maximum `size_t` to read all remaining rows.
         *  The vector grows as rows are appended. A CSV error returns false and may
         *  leave an already consumed prefix in `out`.
         *  Ordinary EOF clears `error` and returns true only if this call produced rows.
         */
        template<class Record, csv::enable_if_t<internals::supports_record_read<Record>(), int> = 0>
        bool try_read_chunk(std::vector<Record>& out, size_t max_rows, CSVError& error) {
            return read_mapped_chunk<false>(out, max_rows, error);
        }

        ///@}

        /** @name CSV Metadata */
        ///@{
        /** Return the resolved parsing format for this CSV source.
         *
         * The returned format includes the inferred delimiter and header, active
         * column names, and total input budget. Reusing an automatic budget on a
         * new reader scales it for that reader's worker count.
         */
        CSVFormat get_format() const;

        /** Return the active column names in CSV order. */
        const std::vector<std::string>& get_col_names() const{
            static const std::vector<std::string> empty_col_names;
            return (this->col_names) ? this->col_names->get_col_names() : empty_col_names;
        }

        /** Internal accessor for preserving resolved column-name lookup policy across helper types. */
        internals::ConstColNamesPtr col_names_ptr() const noexcept {
            return this->col_names;
        }

        /** Return the index of `col_name`, or `csv::CSV_NOT_FOUND` if absent. */
        int index_of(csv::string_view col_name) const {
            return this->col_names->index_of(col_name);
        }
        ///@}

        /** Visit remaining data rows in order on the calling thread.
         *
         *  The callback receives a CSVRowView. All borrowed text expires
         *  when it returns. Return void to visit every row, bool to
         *  continue (true) or stop successfully (false), or CSVError to
         *  continue on success and stop on error. A successful stop consumes
         *  the delivered row. The next read starts at the following record.
         *
         *  Prefer void for a full scan. Stoppable callbacks use bounded
         *  serial reads and disable parallel window prefetching even when
         *  they always continue. A stop may wait for in-flight workers.
         *
         *  Do not read from, move or destroy this reader inside a callback.
         *  Callback exceptions propagate unchanged. Errors and exceptions
         *  end traversal and leave the reader in a failed state.
         *
         *  @return An empty error on completion or intentional stop, or
         *          the first reader or callback error.
         */
        template<class Callback>
        CSVError for_each_row(Callback&& callback);

        /** @name CSV Metadata: Attributes */
        ///@{
        /** Whether no data rows have been successfully returned yet.
         *
         *  This is historical consumption metadata equivalent to `n_rows() == 0`;
         *  it does not report whether unread rows remain. Use has_next_row() or
         *  try_has_next_row() for non-consuming lookahead.
         */
        CONSTEXPR bool empty() const noexcept { return this->n_rows() == 0; }

        /** Retrieves the number of rows that have been read so far */
        CONSTEXPR size_t n_rows() const noexcept { return this->_n_rows; }

        /** Whether or not CSV was prefixed with a UTF-8 bom */
        bool utf8_bom() const noexcept { return this->parser->utf8_bom(); }

        /** Return speculative-parsing counters for filename-backed readers. */
        internals::SpeculativeParseDiagnostics speculative_diagnostics() const noexcept {
            return this->parser ? this->parser->speculative_diagnostics()
                : internals::SpeculativeParseDiagnostics();
        }

        /** Return the number of parser worker threads used by the active parser. */
        size_t parse_worker_count() const noexcept {
            return this->parser ? this->parser->parse_worker_count() : 1;
        }
        ///@}

    protected:
        /**
         * \defgroup csv_internal CSV Parser Internals
         * @brief Internals of CSVReader. Only maintainers and those looking to
         *        extend the parser should read this.
         * @{
         */

        /** Sets this reader's column names and associated data */
        void set_col_names(const std::vector<std::string>&);

        /** @name CSV Settings **/
        ///@{
        CSVFormat _format;
        ///@}

        /** @name Parser State */
        ///@{
        /** Pointer to a object containing column information */
        internals::ColNamesPtr col_names = std::make_shared<internals::ColNames>();

        /** Helper class which actually does the parsing */
        std::unique_ptr<internals::parser::CSVParserDriverBase> parser = nullptr;

        /** Queue of parsed CSV rows */
        std::unique_ptr<internals::ReaderQueue<CSVRow>> records;

        /**
         * Optional owned stream used by two paths:
         *  1) Emscripten filename-constructor fallback to stream parsing
         *  2) Opt-in ownership constructor taking std::unique_ptr<std::istream>
         */
        std::unique_ptr<std::istream> owned_stream = nullptr;

        size_t n_cols = 0;  /**< The number of columns in this CSV */
        size_t _n_rows = 0; /**< How many rows (minus header) have been read so far */

        /** @name Worker Reading Functions
         *
         *  Functions that actively drive parser execution and produce rows.
         */
        ///@{
        bool read_csv(size_t bytes = internals::CSV_CHUNK_SIZE_DEFAULT);
        ///@}

        /**@}*/

    private:
        CSVReader() = default;
        CSVError error_;
        // Binding plans determine the staged record type at runtime. The
        // reader needs type erasure only when changing consumption modes.
        std::shared_ptr<const void> active_plan_;
        // With a plan this holds staged bound records. Without a plan it
        // holds unread callback batches after a successful stop. Both
        // provide the next resident offset when changing read modes.
        std::shared_ptr<void> active_queue_;
        bool (*next_offset_)(void*, size_t&) = nullptr;
        size_t physical_record_ = 0;
        struct RecordBinding {
            using ReadChunk = bool (*)(RecordBinding&, CSVReader&, void*, size_t, CSVError&);

            RecordBinding(const void* record_type, ReadChunk chunk_reader)
                : type(record_type), read_chunk(chunk_reader) {}
            virtual ~RecordBinding() = default;
            virtual bool read(CSVReader&, void*, CSVError&) = 0;
            const void* const type;
            const ReadChunk read_chunk;
        };

        // Retain only the last implicit mapping. Published views survive a change
        // of mapping until a new direct record is successfully published.
        std::unique_ptr<RecordBinding> record_binding_;
        struct RecordViews {
            std::shared_ptr<void> current;
            std::shared_ptr<void> previous;
            bool retain_previous = false;
        };
        std::unique_ptr<RecordViews> record_views_;

        template<class Record>
        static const void* record_type() noexcept {
            static char identity;
            return &identity;
        }

        template<class Record, bool Batch = false, bool ForcePrivate = false>
        CSV_FORCE_INLINE RecordBinding* record_binding_for(CSVError& error) {
            if ((!record_binding_ || record_binding_->type != record_type<Record>() ||
                (Batch && !record_binding_->read_chunk)) &&
                !configure_record_binding<Record, Batch, ForcePrivate>(error)) return nullptr;
            return record_binding_.get();
        }

        template<bool ForcePrivate, class Record>
        bool read_mapped_chunk(std::vector<Record>& out, size_t max_rows, CSVError& error) {
            out.clear();
            if (!validate_chunk_size(max_rows, error)) return false;
            if (error_) { error = error_; return false; }
            auto* binding = record_binding_for<Record, true, ForcePrivate>(error);
            return binding && binding->read_chunk(*binding, *this, std::addressof(out), max_rows, error);
        }

        template<class Row, class... T>
        struct TypedRecordBinding final : RecordBinding {
            template<bool Batch>
            explicit TypedRecordBinding(std::integral_constant<bool, Batch> batch, T Row::*... members)
                : RecordBinding(record_type<Row>(), chunk_reader(batch)), members_(members...) {}

            bool read(CSVReader& reader, void* destination, CSVError& error) override {
                return reader.try_read_binding(binding_, error,
                    [&, destination](typename CSVBinding<T...>::Record& row) {
                        std::shared_ptr<void>* published = nullptr;
                        constexpr size_t views = CSVBinding<T...>::view_count;
                        IF_CONSTEXPR (views != 0) {
                            if (!reader.record_views_) reader.record_views_.reset(new RecordViews);
                            auto& storage = *reader.record_views_;
                            if (storage.retain_previous) {
                                // Postfix needs the old bytes through this successful read.
                                storage.current.swap(storage.previous);
                            }
                            published = &storage.current;
                        }
                        binding_.publish_values(row, published, static_cast<Row*>(destination), members_);
                    });
            }

            CSVBinding<T...> binding_;
            std::tuple<T Row::*...> members_;

        private:
            // Instantiate vector operations only when the batch API is used. A scalar
            // read into an existing record does not require copying or moving it.
            static ReadChunk chunk_reader(std::false_type) noexcept { return nullptr; }
            static ReadChunk chunk_reader(std::true_type) noexcept { return &collect_chunk; }

            static bool collect_chunk(RecordBinding& binding, CSVReader& reader, void* destination,
                size_t max_rows, CSVError& error) {
                using CanCollect = std::integral_constant<bool,
                    CSVBinding<T...>::view_count == 0 && CanCollectRecord<Row>::value>;
                return static_cast<TypedRecordBinding&>(binding).collect(
                    reader, destination, max_rows, error, CanCollect{});
            }

            bool collect(CSVReader& reader, void* destination, size_t max_rows,
                CSVError& error, std::true_type) {
                auto& out = *static_cast<std::vector<Row>*>(destination);
                const auto append = [this, &out](typename CSVBinding<T...>::Record& staged) {
                    Row record{};
                    binding_.publish_values(staged, nullptr, std::addressof(record), members_);
                    using PushValue = typename std::conditional<std::is_move_constructible<Row>::value,
                        Row&&, const Row&>::type;
                    out.push_back(static_cast<PushValue>(record));
                };
                return reader.try_read_binding_chunk(binding_, out, max_rows, error, append);
            }

            bool collect(CSVReader&, void*, size_t, CSVError& error, std::false_type) {
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    CSVBinding<T...>::view_count
                    ? "read_chunk() requires owning mapped text; use std::string for batch records."
                    : "read_chunk() requires a default-constructible record that can be moved or copied.");
            }
        };

        template<class Row, bool Batch>
        struct RecordBinder {
            const CSVReader& reader;
            std::unique_ptr<RecordBinding>& binding;
            CSVError& error;

            template<class... Owner, class... T>
            void operator()(const internals::RecordColumn<Owner, T>&... columns) const {
                if (error) return;
                if (binding) {
                    internals::fail_static(error, CSVErrorCode::InvalidArgument,
                        "A record mapping must bind its columns in one call.");
                    return;
                }
                // The constructor accepts only member pointers implicitly convertible to Row's.
                std::unique_ptr<TypedRecordBinding<Row, T...>> candidate(
                    new TypedRecordBinding<Row, T...>(std::integral_constant<bool, Batch>{}, columns.member...));
                if (candidate->binding_.configure(reader.col_names, reader.n_cols, error, columns...))
                    binding = std::move(candidate);
            }
        };

        template<class Row, bool Batch, bool ForcePrivate = false>
        bool configure_record_binding(CSVError& error) {
            error.clear();
            if (error_) { error = error_; return false; }
            std::unique_ptr<RecordBinding> candidate;
            RecordBinder<Row, Batch> binder{*this, candidate, error};
            internals::reflection::visit_columns<Row, ForcePrivate, true>(binder);
            if (error) return false;
            if (!candidate)
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "A record mapping must bind at least one column.");
            record_binding_ = std::move(candidate);
            return true;
        }

        bool accept_width(size_t width, csv::string_view raw);
        bool accept_queued_width(size_t width, size_t offset, size_t length);
        CSV_FORCE_INLINE bool matches_nonempty_width(size_t width) const noexcept {
            return width == n_cols && width != 0;
        }
        void finish_special_read();
        bool read_buffered_row(CSVRow& row);

        template<class Binding, class Publish>
        bool read_buffered_binding(Binding& binding, const Publish& publish) {
            CSVRow row;
            if (!read_buffered_row(row) ||
                !binding.convert_ordinary(physical_record_, row, error_, publish)) return false;
            ++_n_rows;
            return true;
        }

        template<class Binding, class Publish>
        bool try_read_binding(Binding& binding, CSVError& error, const Publish& publish) {
            error.clear();
            if (error_) { error = error_; return false; }
            if (active_plan_.get() != binding.plan_.get()) {
                if (read_buffered_binding(binding, publish)) return true;
                if (error_) { error = error_; return false; }
                activate_binding(binding);
            }
            const bool ok =
#if CSV_ENABLE_THREADS
                active_queue_ ? read_threaded_binding(binding, publish) :
#endif
                binding.plan_->dense ? read_dense_binding(binding, publish) :
                read_serial_binding(binding, publish);
            if (!ok) error = error_;
            return ok;
        }

        template<class Binding, class Row, class Publish>
        bool try_read_binding_chunk(Binding& binding, std::vector<Row>& out, size_t max_rows,
            CSVError& error, const Publish& publish) {
            if (active_plan_.get() != binding.plan_.get()) {
                while (out.size() < max_rows && read_buffered_binding(binding, publish)) {}
                if (error_) { error = error_; return false; }
                if (out.size() == max_rows) return true;
                activate_binding(binding);
            }
#if CSV_ENABLE_THREADS
            if (active_queue_) {
                read_threaded_binding_chunk(binding, out, max_rows, publish);
            } else
#endif
            if (binding.plan_->dense) {
                while (out.size() < max_rows && read_dense_binding(binding, publish)) {}
            } else {
                while (out.size() < max_rows && read_serial_binding(binding, publish)) {}
            }
            error = error_;
            return !error && !out.empty();
        }

#if CSV_ENABLE_THREADS
        template<class Binding>
        using BoundQueue = internals::ReaderQueue<typename Binding::Record>;
#endif

        template<class Binding>
        void activate_binding(const Binding& binding) {
#if CSV_ENABLE_THREADS
            if (records->shared()) {
                using Queue = BoundQueue<Binding>;
                active_queue_ = std::make_shared<Queue>();
                next_offset_ = [](void* ptr, size_t& offset) {
                    auto& queue = *static_cast<Queue*>(ptr);
                    if (!queue.has_rows()) return false;
                    offset = queue.pop().source_offset;
                    return true;
                };
            }
#endif
            active_plan_ = binding.plan_;
        }

        template<class Binding, class Publish>
        CSV_FORCE_INLINE bool commit_read_binding(Binding& binding, typename Binding::Record& row,
            const Publish& publish) {
            if (!binding.commit(physical_record_, row, error_, publish)) return false;
            ++_n_rows;
            return true;
        }

        template<class Binding, class Publish>
        CSV_FORCE_INLINE bool read_dense_binding(Binding& binding, const Publish& publish) {
            if (!parser->next_typed(*binding.plan_, binding.staged_))
                return read_serial_binding(binding, publish);
            ++physical_record_;
            return commit_read_binding(binding, binding.staged_, publish);
        }

        template<class Binding, class Publish>
        bool read_serial_binding(Binding& binding, const Publish& publish) {
            auto sink = binding.serial_sink();
            while (parser->next_bound(_chunk_size, sink)) {
                ++physical_record_;
                const size_t width = binding.staged_.width;
                if (!matches_nonempty_width(width)) {
                    if (!accept_width(width, binding.raw_)) {
                        if (error_) return false;
                        continue;
                    }
                }
                return commit_read_binding(binding, binding.staged_, publish);
            }
            error_ = parser->error();
            return false;
        }

#if CSV_ENABLE_THREADS
        template<class Binding>
        struct BoundReadWindow {
            // The queue and plan outlive the worker independently of the binding
            // and its caller-owned destinations.
            CSVReader& reader;
            BoundQueue<Binding>& queue;

            void operator()() const {
                using Plan = typename Binding::Plan;
                using Record = typename Binding::Record;
                reader.parser->next_staged_window<internals::parser::BoundChunkParser<Plan, Record>, std::vector<Record>>(
                    reader._chunk_size, static_cast<const Plan*>(reader.active_plan_.get()), *queue.shared());
            }
        };

        template<class Record>
        CSV_FORCE_INLINE bool accept_bound_record(const Record& row) {
            ++physical_record_;
            return matches_nonempty_width(row.width) ||
                accept_queued_width(row.width, row.source_offset, row.raw_length);
        }

        template<class Binding, class Publish>
        bool read_threaded_binding(Binding& binding, const Publish& publish) {
            auto& queue = *static_cast<BoundQueue<Binding>*>(active_queue_.get());
            const BoundReadWindow<Binding> parse{*this, queue};
            while (ensure_queued_rows(queue, parse)) {
                auto row = queue.pop();
                if (accept_bound_record(row)) return commit_read_binding(binding, row, publish);
                if (error_) return false;
            }
            return false;
        }

        template<class Binding, class Row, class Publish>
        void read_threaded_binding_chunk(Binding& binding, std::vector<Row>& out, size_t max_rows,
            const Publish& publish) {
            auto& queue = *static_cast<BoundQueue<Binding>*>(active_queue_.get());
            const BoundReadWindow<Binding> parse{*this, queue};
            drain_reader_chunks(queue, parse, out, max_rows, [](size_t) {},
                [this, &binding, &publish](typename Binding::Record&& staged) {
                    if (accept_bound_record(staged)) return commit_read_binding(binding, staged, publish);
                    return !error_;
                });
            // Consumed staging slots can still own strings from skipped records or
            // swapped destinations. Release them when the detached batch is done.
            if (error_ || queue.local().empty()) queue.local().clear();
        }
#endif

        // Release waiting consumers even when the source throws. The scheduler
        // transports the exception to the caller after the worker has finished.
        template<class Queue, class Parse>
        static void publish_rows(Queue& queue, const Parse& parse) {
            queue.notify_all();
            CSV_TRY { parse(); }
            CSV_CATCH((...), { queue.kill_all(); throw; })
            queue.kill_all();
        }

        template<class Queue, class Parse>
        bool request_rows(Queue& queue, Parse parse) {
            if (queue.is_waitable()) {
                queue.wait();
                return true;
            }
            read_scheduler_.join();
            if (queue.has_rows()) return true;
            read_scheduler_.rethrow_exception_if_any();
            if (!source_can_read_more()) return false;
            read_scheduler_.run([&queue, parse] { publish_rows(queue, parse); },
                [&queue] { queue.notify_all(); });
            return true;
        }

        template<class Queue, class Parse>
        CSV_FORCE_INLINE bool ensure_queued_rows(Queue& queue, const Parse& parse) {
            while (!queue.has_rows()) {
                if (!request_rows(queue, parse)) return false;
            }
            return true;
        }

        template<class Record, class Prepare, class Append>
        bool read_ordinary_chunk(std::vector<Record>& out, size_t max_rows, CSVError& error,
            const Prepare& prepare, const Append& append) {
            out.clear();
            if (!validate_chunk_size(max_rows, error)) return false;
            if (active_plan_ || active_queue_) finish_special_read();

            const auto consume = [this, &append](CSVRow row) {
                if (accept_ordinary_row(row)) {
                    // As in a single read, consume this row before calling user
                    // code. Leave later rows queued until construction succeeds.
                    ++_n_rows;
                    append(std::move(row));
                }
                return !error_;
            };
            drain_reader_chunks(*records, [this] { parser->next_rows(); },
                out, max_rows, prepare, consume);
            error = error_;
            return !error && !out.empty();
        }

        template<class Queue, class Parse, class Row, class Prepare, class Consume>
        void drain_reader_chunks(Queue& queue, const Parse& parse, std::vector<Row>& out,
            size_t max_rows, const Prepare& prepare, const Consume& consume) {
            while (out.size() < max_rows && !error_ && ensure_queued_rows(queue, parse)) {
                drain_reader_batch(queue, max_rows - out.size(), prepare, consume);
            }
        }

        template<class Queue, class Prepare, class Consume>
        void drain_reader_batch(Queue& queue, size_t remaining,
            const Prepare& prepare, const Consume& consume) {
            const size_t count = queue.prepare_batch(remaining);
            prepare(count);
            for (size_t i = 0; i < count; ++i) {
                if (!consume(std::move(queue.local().take_front()))) break;
            }
        }

        void open_file(csv::string_view filename, const CSVFormat& format);

        /** @name Reader Scheduling: Flags and State */
        ///@{
        size_t _chunk_size = internals::CSV_CHUNK_SIZE_DEFAULT; /**< Current chunk size in bytes */
        internals::CSVReadScheduler read_scheduler_;
        ///@}

        void move_state_from(CSVReader& other) noexcept {
            active_plan_ = std::move(other.active_plan_);
            active_queue_ = std::move(other.active_queue_);
            next_offset_ = other.next_offset_;
            physical_record_ = other.physical_record_;
            record_binding_ = std::move(other.record_binding_);
            record_views_ = std::move(other.record_views_);
            this->_format = std::move(other._format);
            this->error_ = std::move(other.error_);
            this->col_names = std::move(other.col_names);
            this->parser = std::move(other.parser);
            this->records = std::move(other.records);
            this->owned_stream = std::move(other.owned_stream);
            this->n_cols = other.n_cols;
            this->_n_rows = other._n_rows;
            this->_chunk_size = other._chunk_size;
            this->read_scheduler_ = std::move(other.read_scheduler_);
            other.reset_after_move();
        }

        void reset_after_move() noexcept {
            this->n_cols = 0;
            this->_n_rows = 0;
            this->_chunk_size = internals::CSV_CHUNK_SIZE_DEFAULT;
        }

        /** @name Format and Header Helpers
         *
         *  Parser bootstrap and metadata/header handling shared across mmap and stream paths.
         */
        ///@{
        /** Shared parser installation after source-specific bootstrap has completed
         *  in concrete parser implementations.
         */
        void init_parser(std::unique_ptr<internals::parser::CSVParserDriverBase> parser);

        template<typename TStream,
            csv::enable_if_t<std::is_base_of<std::istream, TStream>::value, int> = 0>
        void init_from_stream(TStream& source, const CSVFormat& format) {
            this->init_parser(
                std::unique_ptr<internals::parser::CSVParserDriverBase>(
                    new internals::parser::StreamParser<TStream>(source, format, this->col_names)
                )
            );
        }

        /** Read until the header row is consumed (or EOF) to get metadata */
        void initial_read();

        ///@}

        /** @name Reading Helpers
         *
         *  Shared consumer-side logic used by both single-row and batch reads.
         */
        ///@{
        // A THROW-policy mismatch records a terminal error in error_.
        CSV_FORCE_INLINE bool row_is_returnable(const CSVRow& candidate) {
            const size_t width = candidate.size();
            if (matches_nonempty_width(width)) return true;
            if (!candidate.data) return internals::packed_row_too_large(error_);
            return accept_queued_width(width, candidate.byte_offset(), candidate.raw_length());
        }

        /** Count a consumed physical record and apply the variable-column policy. */
        CSV_FORCE_INLINE bool accept_ordinary_row(const CSVRow& candidate) {
            ++physical_record_;
            return row_is_returnable(candidate);
        }

        /**
         * Wait for a row to become available, returning false at EOF or on error.
         */
        CSV_FORCE_INLINE bool check_for_rows() {
            return !error_ && (records->has_rows() || wait_for_rows());
        }

        bool wait_for_rows();
        bool source_can_read_more();

        static bool validate_chunk_size(size_t max_rows, CSVError& error);
        ///@}
    };

    #if defined(CSV_HAS_CXX20) && CSV_EXCEPTIONS_ENABLED
    static_assert(
        internals::csv_write_rows_input_range<CSVReader>,
        "CSVReader must remain compatible with csv::DelimWriter::write_rows()."
    );
    #endif
}
