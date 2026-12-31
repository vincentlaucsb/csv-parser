/** @file
 *  @brief Reusable column bindings for CSVReader.
 */
#pragma once
#include "csv_row.hpp"
#include "parser/bound_row.hpp"
#include "reflection/visitation.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace csv {
    template<class... T> class CSVBinding;

    namespace internals {
        inline bool ColumnSelection::resolve(const ColNames& schema, size_t& physical, CSVError& error) const {
            physical = index;
            if (named) {
                const int found = schema.index_of(name);
                if (found == CSV_NOT_FOUND)
                    return fail(error, CSVErrorCode::ColumnNotFound,
                        make_prefixed_message(ERROR_COLUMN_NOT_FOUND, name));
                physical = static_cast<size_t>(found);
            }
            return true;
        }

        template<class T>
        struct ColumnBinding {
            ColumnSelection selection;
            T* destination;
        };

        template<class T> T& binding_target(T*);
        template<class T> T& binding_target(ColumnBinding<T>*);
        template<class T> T& binding_target(const ColumnBinding<T>*);

        template<class... Args>
        using binding_for = CSVBinding<typename std::remove_reference<decltype(binding_target(
            static_cast<typename std::remove_reference<Args>::type*>(nullptr)))>::type...>;

        // Only records containing views need a handle to the backing chunk.
        template<bool Views>
        struct BoundViewOwner {
            std::shared_ptr<void>* backing() noexcept { return nullptr; }
        };

        template<>
        struct BoundViewOwner<true> {
            std::shared_ptr<void>* backing() noexcept { return &owner; }
            std::shared_ptr<void> owner;
        };

        inline CSVConversionError stage_bound_value(csv::string_view text, csv::string_view& value) {
            value = text;
            return CSVConversionError::None;
        }

        template<class T>
        CSVConversionError stage_bound_value(csv::string_view text, T& value) {
            return convert_field_span(text, value);
        }

        inline CSVConversionError stage_bound_value(csv::string_view text, std::string& value) {
            value.assign(text.empty() ? "" : text.data(), text.size());
            return CSVConversionError::None;
        }

        // Shared by the string fields of one complete-record attempt.
        // Neither the scalar callbacks nor numeric records need this state.
        struct BoundStringScan {
            const simd::SentinelVecs& sentinels;
            const ParseFlagMap& flags;
            csv::string_view bytes;
            simd::StructuralMasks masks;
        };

        // Parse into staging storage. A prefix becomes a field only once
        // the caller has checked its delimiter or record terminator.
        struct BoundCursor {
            const char* pos;
            const char* end;
            BoundStringScan* strings;

            CSV_FORCE_INLINE bool delimiter(char expected) {
                return pos != end && *pos++ == expected;
            }

            template<class T>
            CSV_FORCE_INLINE typename std::enable_if<std::is_integral<T>::value, bool>::type
            read(T& value) {
                std::int64_t parsed;
                return classify_scalar::parse_integer_prefix(pos, end, parsed) &&
                    assign_scalar(parsed, value) == CSVConversionError::None;
            }

            CSV_FORCE_INLINE bool read(bool& value) {
                return classify_scalar::parse_bool_prefix(pos, end, value);
            }

            template<class T>
            CSV_FORCE_INLINE typename std::enable_if<std::is_floating_point<T>::value, bool>::type
            read(T& value) {
                const char* start = pos;
                double parsed;
                if (!classify_scalar::parse_float_prefix(pos, end, parsed)) return false;
                // Whole integers use int64 conversion, including positive
                // zero for "-0". Preserve exact rounding and bigint errors.
                if ((pos - start > 15 || (parsed == 0 && *start == '-')) &&
                    csv::string_view(start, pos - start).find_first_of(".eE") == csv::string_view::npos)
                    return false;
                value = static_cast<T>(parsed);
                return true;
            }

            template<class T>
            CSV_FORCE_INLINE typename std::enable_if<reflection::is_bound_timestamp<T>::value, bool>::type
            read(T& value) {
                std::uint64_t parsed;
                return classify_scalar::parse_timestamp_prefix(pos, end, parsed) &&
                    assign_scalar(parsed, value) == CSVConversionError::None;
            }

            static std::string* storage(std::string& value) { return &value; }
            static std::string* storage(csv::string_view&) { return nullptr; }

            template<class String>
            bool read_quoted(String& value) {
                const char marker = *pos++;
                const char* start = pos;
                auto* owned = storage(value);
                size_t pairs = 0;
                while (pos != end) {
                    const auto quote = static_cast<const char*>(std::memchr(pos, marker, end - pos));
                    if (!quote || quote + 1 == end) return false;
                    const auto action = quote_action(strings->flags[quote[1]]);
                    if (action == QuoteAction::Doubled) {
                        // Escaped views need the scanner's retained quote arena.
                        if (!owned) return false;
                        ++pairs;
                        pos = quote + 2;
                        continue;
                    }
                    // Keep permissive literal quotes and ambiguous input
                    // on the scanner path, starting at the original record.
                    if (action != QuoteAction::Close) return false;
                    pos = quote + 1;
                    const csv::string_view field(start, quote - start);
                    if (pairs) {
                        // Each accepted pair loses exactly one byte. Sizing
                        // for the raw span can force a short string to allocate.
                        owned->resize(field.size() - pairs);
                        simd::compact_doubled_quotes(field, &(*owned)[0], strings->flags);
                    } else {
                        stage_bound_value(field, value);
                    }
                    return true;
                }
                return false;
            }

            template<class String>
            CSV_FORCE_INLINE bool read_string(String& value) {
                if (!strings) return false;
                const auto& flags = strings->flags;
                if (pos != end && flags[*pos] == ParseFlags::QUOTE)
                    return read_quoted(value);

                const char* start = pos;
#if CSV_SIMD_ENABLED
                // Numeric and quoted fields can skip past the cached
                // block. Always resume relative to this record's base.
                const auto base = strings->bytes.data();
                pos = base + simd::find_next_non_special(strings->bytes, pos - base,
                    strings->sentinels, false, strings->masks);
#endif
                while (pos != end && flags[*pos] == ParseFlags::NOT_SPECIAL) ++pos;
                stage_bound_value(csv::string_view(start, pos - start), value);
                return true;
            }

            CSV_FORCE_INLINE bool read(csv::string_view& value) { return read_string(value); }
            CSV_FORCE_INLINE bool read(std::string& value) { return read_string(value); }
        };

        template<class T>
        void commit_bound_value(T& destination, T& value) {
            destination = value;
        }

        inline void commit_bound_value(std::string& destination, std::string& value) {
            destination.swap(value);
        }

        template<class T>
        CSV_FORCE_INLINE T& bound_destination(std::nullptr_t, T* destination) {
            return *destination;
        }

        template<class Record, class T>
        CSV_FORCE_INLINE T& bound_destination(Record* record, T Record::*member) {
            return record->*member;
        }

        template<class Value>
        constexpr size_t bound_type_count(std::tuple<>*) { return 0; }

        template<class Value, class First, class... Rest>
        constexpr size_t bound_type_count(std::tuple<First, Rest...>*) {
            return std::is_same<First, Value>::value +
                bound_type_count<Value>(static_cast<std::tuple<Rest...>*>(nullptr));
        }

        inline bool fail_bound_read(CSVError& error, CSVErrorCode code,
            size_t record, size_t column, const char* message) {
            return fail(error, code, "Record " + std::to_string(record) +
                ", column " + std::to_string(column) + ": " + message);
        }
    }

    /** Select a zero-based physical column and a destination lvalue. */
    template<class T>
    internals::ColumnBinding<T> column(size_t index, T& destination) {
        return { { index, {}, false }, std::addressof(destination) };
    }

    /** Select a column by name according to the reader's column-name policy. */
    template<class T>
    internals::ColumnBinding<T> column(csv::string_view name, T& destination) {
        return { { 0, name.empty() ? std::string() : std::string(name.data(), name.size()), true },
            std::addressof(destination) };
    }

    /** Reusable mapping from physical CSV columns to destination lvalues.
     *
     *  Obtain a binding from CSVReader. Destinations must outlive its use.
     *  A successfully published string view stays valid until the next successful
     *  read into the binding, or until the binding is replaced or destroyed.
     *  Failed reads and EOF preserve the prior values and views.
     */
    template<class... T>
    class CSVBinding {
    public:
        CSVBinding() = default;
        CSVBinding(CSVBinding&&) = default;
        CSVBinding& operator=(CSVBinding&&) = default;
        CSVBinding(const CSVBinding&) = delete;
        CSVBinding& operator=(const CSVBinding&) = delete;

    private:
        friend class CSVReader;

        static constexpr size_t view_count =
            internals::bound_type_count<csv::string_view>(static_cast<std::tuple<T...>*>(nullptr));

        struct Record : internals::BoundViewOwner<(view_count != 0)> {
            std::tuple<T...> values{};
            size_t width = 0;
            size_t failed = sizeof...(T);
#if CSV_ENABLE_THREADS
            size_t source_offset = 0;
            size_t raw_length = 0;
#endif
            CSVConversionError conversion = CSVConversionError::None;
        };

        struct Plan {
            using Stage = void (*)(Record&, csv::string_view);

            std::vector<size_t> columns;
            std::array<size_t, sizeof...(T)> heads;
            std::array<size_t, sizeof...(T)> next;
            std::array<Stage, sizeof...(T)> stages;
            using Read = internals::parser::BoundRowSink::Read;
            std::array<Read, sizeof...(T)> readers;
            bool dense = false;
            bool ordered = true;
#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
            bool ascending = false;
#endif

            void begin(Record& row) const noexcept {
                row.failed = sizeof...(T);
            }

            void field(Record& row, size_t slot, csv::string_view text) const {
                // Later arguments cannot replace the row's first conversion error.
                for (size_t index = heads[slot]; index < row.failed; index = next[index])
                    stages[index](row, text);
            }

            template<size_t I>
            static void stage_value(Record& row, csv::string_view text) {
                const auto conversion = internals::stage_bound_value(text, std::get<I>(row.values));
                if (conversion != CSVConversionError::None) {
                    row.failed = I;
                    row.conversion = conversion;
                }
            }

            template<size_t I>
            static const char* read_value(void* record, const char* start, const char* end,
                internals::BoundStringScan* strings) {
                internals::BoundCursor cursor{start, end, strings};
                auto& value = std::get<I>(static_cast<Record*>(record)->values);
                return cursor.read(value) ? cursor.pos : nullptr;
            }

            // A one-to-one permutation can still consume the input in
            // physical order. Identity mappings inline each conversion.
            CSV_FORCE_INLINE bool read_permuted(internals::BoundCursor& cursor, char delimiter, Record& row) const {
                for (size_t i = 0; i < sizeof...(T); ++i) {
                    if (i && !cursor.delimiter(delimiter)) return false;
                    cursor.pos = readers[i](&row, cursor.pos, cursor.end, cursor.strings);
                    if (!cursor.pos) return false;
                }
                return true;
            }

            template<size_t I>
            static CSV_FORCE_INLINE typename std::enable_if<I == sizeof...(T), bool>::type
            read_fields(internals::BoundCursor&, char, Record&) { return true; }

            template<size_t I>
            static CSV_FORCE_INLINE typename std::enable_if<I < sizeof...(T), bool>::type
            read_fields(internals::BoundCursor& cursor, char delimiter, Record& row) {
                IF_CONSTEXPR (I != 0) {
                    if (!cursor.delimiter(delimiter)) return false;
                }
                return cursor.read(std::get<I>(row.values)) && read_fields<I + 1>(cursor, delimiter, row);
            }

            // A zero length leaves the entire record to the CSV scanner,
            // including ambiguous quotes, short windows and conversion diagnostics.
            CSV_FORCE_INLINE size_t read_record(csv::string_view bytes,
                const internals::simd::SentinelVecs& sentinels, const internals::ParseFlagMap& flags,
                const std::shared_ptr<void>& owner, Record& row) const {
                constexpr auto strings = view_count +
                    internals::bound_type_count<std::string>(static_cast<std::tuple<T...>*>(nullptr));
                const char delimiter = sentinels.v_delim[0];
                IF_CONSTEXPR (strings != 0) {
                    internals::BoundStringScan scan{sentinels, flags, bytes, {}};
                    return scan_record(bytes, delimiter, owner, row, &scan);
                }
                return scan_record(bytes, delimiter, owner, row, nullptr);
            }

            CSV_FORCE_INLINE size_t scan_record(csv::string_view bytes, char delimiter,
                const std::shared_ptr<void>& owner, Record& row, internals::BoundStringScan* strings) const {
                internals::BoundCursor cursor{bytes.data(), bytes.data() + bytes.size(), strings};
                const bool parsed = ordered ? read_fields<0>(cursor, delimiter, row) :
                    read_permuted(cursor, delimiter, row);
                if (!parsed || cursor.pos == cursor.end || cursor.pos == bytes.data()) return 0;
                const size_t length = static_cast<size_t>(cursor.pos - bytes.data());
                if (*cursor.pos == '\r') ++cursor.pos;
                if (cursor.pos == cursor.end || *cursor.pos != '\n') return 0;

                IF_CONSTEXPR (view_count != 0) *row.backing() = owner;
                row.failed = row.width = sizeof...(T);
#if CSV_ENABLE_THREADS
                row.raw_length = length;
#else
                (void)length;
#endif
                return static_cast<size_t>(cursor.pos - bytes.data()) + 1;
            }

            void configure(const std::array<size_t, sizeof...(T)>& indices, size_t width) {
                columns.assign(indices.begin(), indices.end());
                std::sort(columns.begin(), columns.end());
                columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
                // Only a one-to-one mapping of the full input can bypass
                // the scanner's width checks, even for headerless input.
                dense = width != 0 && width == sizeof...(T) && columns.size() == width && columns.back() < width;
#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
                ascending = !dense && columns.size() == sizeof...(T) &&
                    std::is_sorted(indices.begin(), indices.end());
                // Only full-record reads supply the string scanner. Sparse
                // strings can go straight to span staging instead.
                if (!dense) {
                    const std::array<bool, sizeof...(T)> strings = {{ (std::is_same<T, csv::string_view>::value ||
                        std::is_same<T, std::string>::value)... }};
                    for (size_t i = 0; i < sizeof...(T); ++i)
                        if (strings[i]) readers[i] = nullptr;
                }
#endif
                const auto by_argument = readers;
                heads.fill(sizeof...(T));
                // Each physical slot links its destinations in binding argument order.
                for (size_t i = indices.size(); i != 0;) {
                    --i;
                    if (indices[i] != i) ordered = false;
                    // A single destination always occupies slot zero, even
                    // when it projects a later physical column.
                    const size_t slot = sizeof...(T) == 1 ? 0 : static_cast<size_t>(
                        std::lower_bound(columns.begin(), columns.end(), indices[i]) - columns.begin());
                    // Duplicate destinations share a single scanned span.
                    readers[slot] = heads[slot] == sizeof...(T) ? by_argument[i] : nullptr;
                    next[i] = heads[slot];
                    heads[slot] = i;
                }
            }
        };

        bool matches(const internals::ColNamesPtr& schema) const noexcept {
            return schema_ && schema_ == schema;
        }

        template<class... Args>
        bool configure(const internals::ColNamesPtr& schema, size_t width, CSVError& error, Args&&... args) {
            static_assert(sizeof...(T) == sizeof...(Args), "Binding destination count mismatch.");
            error.clear();
            if (!schema || sizeof...(T) == 0)
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "A binding requires a reader and at least one destination.");
            CSVBinding candidate;
            Plan plan;
            if (!candidate.resolve<0>(*schema, error, plan, std::forward<Args>(args)...))
                return false;
            candidate.schema_ = schema;
            plan.configure(candidate.indices_, width);
            candidate.plan_ = std::make_shared<Plan>(std::move(plan));
            *this = std::move(candidate);
            return true;
        }

        template<size_t I>
        bool resolve(const internals::ColNames&, CSVError&, Plan&) {
            return true;
        }

        template<size_t I, class Arg, class... Args>
        bool resolve(const internals::ColNames& schema, CSVError& error, Plan& plan,
            Arg&& arg, Args&&... args) {
            plan.stages[I] = &Plan::template stage_value<I>;
            plan.readers[I] = &Plan::template read_value<I>;
            return resolve_column(schema, error, I, indices_[I], std::get<I>(destinations_),
                std::forward<Arg>(arg)) &&
                resolve<I + 1>(schema, error, plan, std::forward<Args>(args)...);
        }

        template<class Value>
        static bool resolve_column(const internals::ColNames& schema, CSVError& error,
            size_t, size_t& index, Value*& destination, const internals::ColumnBinding<Value>& descriptor) {
            destination = descriptor.destination;
            return descriptor.selection.resolve(schema, index, error);
        }

        template<class Row, class Value>
        static bool resolve_column(const internals::ColNames& schema, CSVError& error,
            size_t, size_t& index, Value*&, const internals::RecordColumn<Row, Value>& descriptor) {
            static_assert(internals::reflection::is_record_column_value<Value>::value,
                "A mapped record member must have a supported mutable field type.");
            if (!descriptor.member)
                return internals::fail_static(error, CSVErrorCode::InvalidArgument,
                    "A record binding requires a non-null member pointer.");
            return descriptor.selection.resolve(schema, index, error);
        }

        template<class Value>
        static bool resolve_column(const internals::ColNames&, CSVError&,
            size_t position, size_t& index, Value*& destination, Value& value) {
            index = position;
            destination = std::addressof(value);
            return true;
        }

#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
        using Mask = internals::simd::Mask;

        // Each set bit ends one field, including the record terminator.
        // Even after a conversion error the width policy needs the count
        // of all remaining fields.
        template<size_t I>
        CSV_FORCE_INLINE typename std::enable_if<I == sizeof...(T), size_t>::type
        stage_plain(const char*, size_t, Mask fields, size_t column, size_t) {
            while (fields) {
                fields &= fields - 1;
                ++column;
            }
            return column;
        }

        template<size_t I>
        CSV_FORCE_INLINE typename std::enable_if<I < sizeof...(T), size_t>::type
        stage_plain(const char* row, size_t start, Mask fields, size_t column, size_t pos) {
            while (fields && column < indices_[I]) {
                const auto end = internals::simd::first_mask_bit(fields);
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(field, start + pos, column, end - pos, plan_->columns);
#endif
                pos = end + 1;
                fields &= fields - 1;
                ++column;
            }
            if (!fields) return column;
            const auto end = internals::simd::first_mask_bit(fields);
            auto& dest = std::get<I>(staged_.values);
            internals::BoundCursor cursor{row + pos, row + end, nullptr};
            const bool numeric = pos != end && cursor.read(dest) && cursor.pos == cursor.end;
            if (!numeric) {
                // Match the DFA's zero offset for an empty field.
                const auto* data = pos == end ? row : row + pos;
                Plan::template stage_value<I>(staged_, csv::string_view(data, end - pos));
            }
#ifdef CSV_TRACE_CAPTURE
            CSV_TRACE_CAPTURE(value, numeric ? "number" : "slice", start + pos, column, row + pos, end - pos);
#endif
            if (staged_.failed == I)
                return stage_plain<sizeof...(T)>(row, start, fields, column, pos);
            return stage_plain<I + 1>(row, start, fields & (fields - 1), column + 1, end + 1);
        }

        static size_t stage_plain_row(void* context, const char* row, size_t start, Mask fields) {
            auto& binding = *static_cast<CSVBinding*>(context);
            binding.plan_->begin(binding.staged_);
            return binding.template stage_plain<0>(row, start, fields, 0, 0);
        }
#endif

        internals::parser::BoundRowSink serial_sink() noexcept {
            return { plan_->columns, plan_->readers.data(), &staged_, staged_.backing(), this,
                &begin_serial_row, &stage_serial_field, &end_serial_row
#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
                , plan_->ascending ? &stage_plain_row : nullptr
#endif
            };
        }

        static void begin_serial_row(void* context) {
            auto& binding = *static_cast<CSVBinding*>(context);
            binding.plan_->begin(binding.staged_);
        }

        static void stage_serial_field(void* context, size_t slot, csv::string_view text) {
            auto& binding = *static_cast<CSVBinding*>(context);
            binding.plan_->field(binding.staged_, slot, text);
        }

        static void end_serial_row(void* context, size_t width, csv::string_view raw, size_t) {
            auto& binding = *static_cast<CSVBinding*>(context);
            binding.staged_.width = width;
            binding.raw_ = raw;
        }

        template<class Publish>
        bool convert_ordinary(size_t record, const CSVRow& row, CSVError& error, const Publish& publish) {
            plan_->begin(staged_);
            staged_.width = row.size();
            IF_CONSTEXPR (view_count != 0) {
                // Ordinary lookahead already owns the decoded record.
                if (*staged_.backing() != row.data) *staged_.backing() = row.data;
            }
            const auto& columns = plan_->columns;
            for (size_t slot = 0; slot < columns.size() && columns[slot] < row.size(); ++slot)
                plan_->field(staged_, slot, row.get_field(columns[slot]));
            return commit(record, staged_, error, publish);
        }

        template<class Publish>
        bool commit(size_t record, Record& row, CSVError& error, const Publish& publish) {
            // Diagnose the first failing binding argument, regardless of physical order.
            if (plan_->columns.back() >= row.width) {
                for (size_t i = 0; i < row.failed; ++i) {
                    const size_t column = indices_[i];
                    if (column >= row.width)
                        return internals::fail_bound_read(error, CSVErrorCode::IndexOutOfBounds,
                            record, column, "Selected column is absent from the record.");
                }
            }
            if (row.failed < sizeof...(T))
                return internals::fail_bound_read(error, CSVErrorCode::ConversionFailed,
                    record, indices_[row.failed], csv_conversion_error_message(row.conversion));

            publish(row);
            return true;
        }

        template<class Target, class Destinations>
        static CSV_FORCE_INLINE void publish_values(Record& row, std::shared_ptr<void>* published,
            Target target, const Destinations& destinations) {
            // A failed conversion must leave the last published chunk alive.
            IF_CONSTEXPR (view_count != 0) {
                if (*published != *row.backing()) *published = *row.backing();
            }
            publish_values<0>(row, target, destinations);
        }

        template<size_t I, class Target, class Destinations>
        static typename std::enable_if<I == sizeof...(T)>::type
        publish_values(Record&, Target, const Destinations&) {}

        template<size_t I, class Target, class Destinations>
        static CSV_FORCE_INLINE typename std::enable_if<I < sizeof...(T)>::type
        publish_values(Record& row, Target target, const Destinations& destinations) {
            internals::commit_bound_value(internals::bound_destination(target, std::get<I>(destinations)),
                std::get<I>(row.values));
            publish_values<I + 1>(row, target, destinations);
        }

        internals::ColNamesPtr schema_;
        std::shared_ptr<const Plan> plan_;
        std::array<size_t, sizeof...(T)> indices_{};
        std::tuple<T*...> destinations_{};
        std::shared_ptr<void> published_;
        Record staged_{};
        csv::string_view raw_;
    };

#ifdef CSV_HAS_REFLECTION
    namespace internals {
        template<std::meta::info Member, bool ForcePrivate, class Record, class... Renames>
        auto reflected_column(Record& record, const Renames&... renames) {
            static_assert(reflection::member_access_allowed<Record, ForcePrivate, Member>(),
                "Reflected destinations must be public, or the record must be annotated "
                "[[=csv::Reflectable]] (built with CSV_ALLOW_PRIVATE, or read with ForcePrivate=true).");
            static_assert(!std::meta::is_bit_field(Member),
                "Reflected destinations must not be bit-fields.");
            return column(reflection::reflected_column_name<Member>(renames...), record.[:Member:]);
        }

        template<bool ForcePrivate, class Reader, class Record, size_t... I, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            std::index_sequence<I...>, const Renames&... renames) {
            static_assert(((std::meta::parent_of(Renames::first_type::value) == ^^Record) && ...),
                "Every rename must refer to a direct member of the bound record type.");
            return reader.try_bind_columns(error,
                reflected_column<reflection::mapped_members<Record>[I], ForcePrivate>(record, renames...)...);
        }

        template<bool ForcePrivate = false, class Reader, class Record, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            const Renames&... renames) {
            static_assert(std::is_class_v<Record> && !std::is_const_v<Record>,
                "A reflected record must be a mutable class or struct.");
            return bind_reflected_columns<ForcePrivate>(reader, error, record,
                std::make_index_sequence<reflection::mapped_members<Record>.size()>{}, renames...);
        }
    }
#endif
}
