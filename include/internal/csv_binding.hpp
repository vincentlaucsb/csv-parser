/** @file
 *  @brief Reusable column bindings for CSVReader.
 */
#pragma once
#include "csv_row.hpp"
#include "parser/bound_row.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#if defined(__cpp_impl_reflection) && __cpp_impl_reflection >= 202506L
#if __has_include(<meta>)
#include <meta>
#if defined(__cpp_lib_reflection) && __cpp_lib_reflection >= 202506L
#define CSV_HAS_REFLECTION
#endif
#endif
#endif

namespace csv {
    template<class... T> class CSVBinding;

#ifdef CSV_HAS_REFLECTION
    /** @name Reflection annotations
     *
     *  Author-side markers for reflected records, applied with the C++26
     *  annotation syntax `[[=csv::Marker]]`. They take effect only for records
     *  mapped by reflection, i.e. those without a csv::record_traits
     *  specialization. A record_traits specialization is authoritative and
     *  ignores these annotations.
     */
    ///@{

    /** Annotate a data member to override its CSV header.
     *
     *  Apply as `[[=csv::Rename("header")]]` to a member. A call-site
     *  csv::rename<Member>(...) passed to CSVReader::bind_record takes
     *  precedence over this annotation.
     *
     *  The header is stored inline because std::string_view is not a structural
     *  type and so cannot be an annotation member. The length is carried in the
     *  template argument, so storage is exactly the size of the literal.
     */
    template<std::size_t N>
    struct Rename {
        char storage[N]{};

        consteval Rename(const char (&literal)[N]) {
            for (std::size_t i = 0; i < N; ++i) storage[i] = literal[i];
        }

        // Exclude the terminator captured from the string literal.
        constexpr std::string_view view() const { return { storage, N - 1 }; }
    };

    template<std::size_t N>
    Rename(const char (&)[N]) -> Rename<N>;

    namespace internals {
        struct TransientAnnotation {};
        struct ReflectableAnnotation {};
    }

    /** Annotate a member with `[[=csv::Transient]]` to omit it from mapping. */
    inline constexpr internals::TransientAnnotation Transient{};

    /** Annotate a class with `[[=csv::Reflectable]]` to allow reflected reads to
     *  write its non-public data members. Define CSV_ALLOW_PRIVATE to grant this
     *  for every reflected record without the per-class marker.
     */
    inline constexpr internals::ReflectableAnnotation Reflectable{};
    ///@}
#endif

    /** Specialize for a record read directly by CSVReader.
     *
     *  Define `template<class Bind> static void columns(Bind bind)` and call
     *  `bind(csv::column("header", &Record::member), ...)` once. A zero-based
     *  physical column index can replace a header name. Members omitted from
     *  the mapping keep their current values.
     */
    template<class Record> struct record_traits;

    namespace internals {
        struct ColumnSelection {
            size_t index;
            std::string name;
            bool named;

            bool resolve(const ColNames& schema, size_t& physical, CSVError& error) const {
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
        };

        template<class T>
        struct ColumnBinding {
            ColumnSelection selection;
            T* destination;
        };

        template<class Record, class T>
        struct RecordColumn {
            ColumnSelection selection;
            T Record::*member;
        };

        template<class T>
        struct is_bound_timestamp : std::false_type {};

        template<class Rep, class Period>
        struct is_bound_timestamp<std::chrono::duration<Rep, Period>> : std::true_type {};

        template<class Duration>
        struct is_bound_timestamp<std::chrono::time_point<std::chrono::system_clock, Duration>>
            : std::true_type {};

        template<class T>
        struct is_record_column_value : std::integral_constant<bool,
            !std::is_const<T>::value && !std::is_volatile<T>::value &&
            (std::is_arithmetic<T>::value || std::is_same<T, std::string>::value ||
                std::is_same<T, csv::string_view>::value || is_bound_timestamp<T>::value)> {};

        template<class Record, class = void>
        struct has_record_traits : std::false_type {};

        template<class Record>
        struct has_record_traits<Record, csv::void_t<decltype(sizeof(record_traits<Record>))>>
            : std::true_type {};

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
            const SentinelVecs& sentinels;
            const ParseFlagMap& flags;
            csv::string_view bytes;
            StructuralMasks masks;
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
            CSV_FORCE_INLINE typename std::enable_if<is_bound_timestamp<T>::value, bool>::type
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
                    const auto action = quote_action(strings->flags[quote[1] + CHAR_OFFSET]);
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
                        compact_doubled_quotes(field, &(*owned)[0], strings->flags);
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
                if (pos != end && flags[*pos + CHAR_OFFSET] == ParseFlags::QUOTE)
                    return read_quoted(value);

                const char* start = pos;
#if CSV_SIMD_ENABLED
                // Numeric and quoted fields can skip past the cached
                // block. Always resume relative to this record's base.
                const auto base = strings->bytes.data();
                pos = base + find_next_non_special(strings->bytes, pos - base,
                    strings->sentinels, false, strings->masks);
#endif
                while (pos != end && flags[*pos + CHAR_OFFSET] == ParseFlags::NOT_SPECIAL) ++pos;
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

    /** Select a zero-based physical column for a mapped record member. */
    template<class Record, class T>
    internals::RecordColumn<Record, T> column(size_t index, T Record::*member) {
        return { { index, {}, false }, member };
    }

    /** Select a named column for a mapped record member. */
    template<class Record, class T>
    internals::RecordColumn<Record, T> column(csv::string_view name, T Record::*member) {
        return { { 0, name.empty() ? std::string() : std::string(name.data(), name.size()), true },
            member };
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
                const internals::SentinelVecs& sentinels, const internals::ParseFlagMap& flags,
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
            static_assert(internals::is_record_column_value<Value>::value,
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

        internals::parser::BoundRowSink serial_sink() noexcept {
            return { plan_->columns, plan_->readers.data(), &staged_, staged_.backing(), this,
                &begin_serial_row, &stage_serial_field, &end_serial_row };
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
        template<class Record>
        inline constexpr auto reflected_members = std::define_static_array(
            std::meta::nonstatic_data_members_of(^^Record, std::meta::access_context::unchecked()));

        // Whether a record may expose its non-public members to reflected reads.
        // ForcePrivate is the call-site override: a reader entry point can grant
        // access for one read of a type the caller does not own and cannot annotate.
        template<class Record, bool ForcePrivate = false>
        consteval bool record_allows_private() {
            if constexpr (ForcePrivate) {
                return true;
            } else {
#ifdef CSV_ALLOW_PRIVATE
                return true;
#else
                return !std::meta::annotations_of_with_type(
                    ^^Record, ^^ReflectableAnnotation).empty();
#endif
            }
        }

        // A [[=csv::Transient]] member is skipped during reflected mapping.
        consteval bool is_transient_member(std::meta::info member) {
            return !std::meta::annotations_of_with_type(member, ^^TransientAnnotation).empty();
        }

        // csv::Rename is a class template, so a member can carry any Rename<N>.
        // Match by template identity rather than by a single concrete type.
        consteval bool is_rename_annotation(std::meta::info annotation) {
            const std::meta::info type = std::meta::type_of(annotation);
            return std::meta::has_template_arguments(type) &&
                std::meta::template_of(type) == ^^csv::Rename;
        }

        consteval std::size_t rename_annotation_count(std::meta::info member) {
            std::size_t count = 0;
            for (std::meta::info annotation : std::meta::annotations_of(member))
                count += is_rename_annotation(annotation);
            return count;
        }

        consteval std::meta::info rename_annotation(std::meta::info member) {
            for (std::meta::info annotation : std::meta::annotations_of(member))
                if (is_rename_annotation(annotation)) return annotation;
            return std::meta::info{};
        }

        // The annotation-supplied header for a member, or its identifier.
        // The returned view refers to static storage and outlives this call.
        template<std::meta::info Member>
        constexpr csv::string_view annotated_column_name() {
            if constexpr (rename_annotation_count(Member) == 0) {
                return std::meta::identifier_of(Member);
            } else {
                static_assert(rename_annotation_count(Member) == 1,
                    "A reflected member can carry only one [[=csv::Rename]] annotation.");
                constexpr std::meta::info annotation = rename_annotation(Member);
                return std::define_static_string(
                    std::meta::extract<typename [:std::meta::type_of(annotation):]>(annotation).view());
            }
        }

        template<std::meta::info Member, class... Renames>
        csv::string_view reflected_column_name(const Renames&... renames) {
            static_assert((0 + ... + (Member == Renames::first_type::value)) <= 1,
                "A reflected member can be renamed only once.");
            // Call-site csv::rename<Member>(...) overrides any [[=csv::Rename]] annotation.
            csv::string_view name = annotated_column_name<Member>();
            ((Member == Renames::first_type::value ? (void)(name = renames.second) : (void)0), ...);
            return name;
        }

        template<class Record, bool ForcePrivate, std::meta::info Member>
        consteval bool member_access_allowed() {
            return std::meta::is_public(Member) || record_allows_private<Record, ForcePrivate>();
        }

        template<std::meta::info Member, bool ForcePrivate, class Record, class... Renames>
        auto reflected_column(Record& record, const Renames&... renames) {
            static_assert(member_access_allowed<Record, ForcePrivate, Member>(),
                "Reflected destinations must be public, or the record must be annotated "
                "[[=csv::Reflectable]] (built with CSV_ALLOW_PRIVATE, or read with ForcePrivate=true).");
            static_assert(!std::meta::is_bit_field(Member),
                "Reflected destinations must not be bit-fields.");
            return column(reflected_column_name<Member>(renames...), record.[:Member:]);
        }

        // The subset of a record's members that reflected mapping binds:
        // every data member except those marked [[=csv::Transient]].
        template<class Record>
        consteval std::vector<std::meta::info> collect_mapped_members() {
            std::vector<std::meta::info> kept;
            for (std::meta::info member : reflected_members<Record>)
                if (!is_transient_member(member)) kept.push_back(member);
            return kept;
        }

        template<class Record>
        inline constexpr auto mapped_members =
            std::define_static_array(collect_mapped_members<Record>());

        template<bool ForcePrivate, class Reader, class Record, size_t... I, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            std::index_sequence<I...>, const Renames&... renames) {
            static_assert(((std::meta::parent_of(Renames::first_type::value) == ^^Record) && ...),
                "Every rename must refer to a direct member of the bound record type.");
            return reader.try_bind_columns(error,
                reflected_column<mapped_members<Record>[I], ForcePrivate>(record, renames...)...);
        }

        template<bool ForcePrivate = false, class Reader, class Record, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            const Renames&... renames) {
            static_assert(std::is_class_v<Record> && !std::is_const_v<Record>,
                "A reflected record must be a mutable class or struct.");
            return bind_reflected_columns<ForcePrivate>(reader, error, record,
                std::make_index_sequence<mapped_members<Record>.size()>{}, renames...);
        }

        template<class Record, bool ForcePrivate, std::meta::info Member>
        consteval bool is_reflected_record_column() {
            using Value = typename [:std::meta::type_of(Member):];
            return member_access_allowed<Record, ForcePrivate, Member>() &&
                !std::meta::is_bit_field(Member) &&
                std::meta::has_identifier(Member) && is_record_column_value<Value>::value;
        }

        template<class Record, bool ForcePrivate, size_t... I>
        constexpr bool has_reflected_record_columns(std::index_sequence<I...>) {
            return sizeof...(I) != 0 &&
                (is_reflected_record_column<Record, ForcePrivate, mapped_members<Record>[I]>() && ...);
        }

        template<class Record, bool ForcePrivate, class Bind, size_t... I>
        void bind_inferred_columns(Bind bind, std::index_sequence<I...>) {
            static_assert((member_access_allowed<Record, ForcePrivate, mapped_members<Record>[I]>() && ...),
                "A reflected read of a non-public member requires [[=csv::Reflectable]], "
                "CSV_ALLOW_PRIVATE, or ForcePrivate=true.");
            bind(column(reflected_column_name<mapped_members<Record>[I]>(),
                &[:mapped_members<Record>[I]:])...);
        }
    }

    /** Override the header used for one member of a reflected record. */
    template<std::meta::info Member>
    auto rename(csv::string_view name) {
        static_assert(std::meta::is_nonstatic_data_member(Member),
            "A rename must refer to a non-static data member.");
        return std::make_pair(std::integral_constant<std::meta::info, Member>{},
            name.empty() ? std::string() : std::string(name.data(), name.size()));
    }
#endif

    namespace internals {
        // A record may own its construction with a static factory, à la C#'s
        // IParsable<T>.Parse. The factory takes the parsed row and returns the
        // record, so it handles types the column-binding engine cannot: those
        // without a default constructor, with const or computed members, or
        // needing validation during construction.
        template<class Record, class = void>
        struct has_csv_row_factory : std::false_type {};

        template<class Record>
        struct has_csv_row_factory<Record, csv::void_t<decltype(
            Record::from_csv_row(std::declval<const CSVRow&>()))>>
            : std::is_convertible<decltype(Record::from_csv_row(std::declval<const CSVRow&>())), Record> {};

        // A record built by its own factory is read through the ordinary CSVRow
        // path, so it is not handled by the column-binding record reader.
        template<class Record>
        constexpr bool uses_record_factory() {
            return std::is_class<Record>::value && !std::is_const<Record>::value &&
                !std::is_volatile<Record>::value && has_csv_row_factory<Record>::value;
        }

        template<class Record, bool ForcePrivate = false>
        constexpr bool supports_record_read() {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!std::is_class_v<Record> || std::is_const_v<Record> ||
                std::is_volatile_v<Record>) {
                return false;
            } else if constexpr (uses_record_factory<Record>()) {
                // A factory-built record reads through the CSVRow path instead.
                return false;
            } else if constexpr (has_record_traits<Record>::value) {
                return true;
            } else if constexpr (!requires { sizeof(Record); }) {
                return false;
            } else if constexpr (std::is_convertible_v<Record&, CSVRow&>) {
                // Keep the ordinary CSVRow overload for callers already using it.
                return false;
            } else {
                return has_reflected_record_columns<Record, ForcePrivate>(
                    std::make_index_sequence<mapped_members<Record>.size()>{});
            }
#else
            // ForcePrivate has no effect without reflection; a single return keeps
            // this usable as a C++11 constexpr function.
            return std::is_class<Record>::value && !std::is_const<Record>::value &&
                !std::is_volatile<Record>::value && has_record_traits<Record>::value &&
                !uses_record_factory<Record>() && !ForcePrivate;
#endif
        }

        template<class Record, bool ForcePrivate = false, class Bind>
        void bind_record_columns(Bind bind) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!has_record_traits<Record>::value) {
                bind_inferred_columns<Record, ForcePrivate>(bind,
                    std::make_index_sequence<mapped_members<Record>.size()>{});
            } else
#endif
            {
                record_traits<Record>::columns(bind);
            }
        }

        // ---- Record serialization (the inverse of record reading) ----
        //
        // These traversals visit a record's mapped fields and headers in binding
        // order. The writer supplies the field visitor so numeric and string
        // formatting stays on its one code path (internals::to_string). The three
        // tiers mirror the read side: a static factory, a csv::record_traits
        // specialization, or C++26 reflection honoring the member annotations.

        // Tier 2: a Bind that reads each record_traits column instead of binding it.
        // It drives the user's existing columns() declaration in reverse.
        template<class Record, class Fn>
        struct RecordFieldVisitor {
            const Record& record;
            Fn& fn;

            template<class... Owner, class... T>
            void operator()(const RecordColumn<Owner, T>&... columns) const {
                // Fold over the columns, emitting each member value in order.
                (void)std::initializer_list<int>{ (fn(record.*columns.member), 0)... };
            }
        };

        template<class Fn>
        struct RecordHeaderVisitor {
            Fn& fn;

            template<class... Owner, class... T>
            void operator()(const RecordColumn<Owner, T>&... columns) const {
                // A record_traits header is the column's resolved name. An
                // index-only column has no header; serialization requires names.
                (void)std::initializer_list<int>{ (emit(columns.selection), 0)... };
            }

            void emit(const ColumnSelection& selection) const {
                static_assert_has_name(selection.named);
                fn(csv::string_view(selection.name));
            }

            // Reported at runtime for a record_traits that selects by index only.
            static void static_assert_has_name(bool) {}
        };

        // A record owning its serialization with a static factory, symmetric to
        // from_csv_row. It returns the ordered fields; an optional header_row()
        // static supplies column names.
        template<class Record, class = void>
        struct has_to_csv_fields : std::false_type {};

        template<class Record>
        struct has_to_csv_fields<Record, csv::void_t<decltype(
            std::declval<const Record&>().to_csv_fields())>> : std::true_type {};

        template<class Record>
        constexpr bool uses_record_write_factory() {
            return std::is_class<Record>::value && has_to_csv_fields<Record>::value;
        }

        // A factory record supplies only data fields unless it also declares a
        // static csv_header() range; traits and reflected records always have headers.
        template<class Record, class = void>
        struct has_csv_header : std::false_type {};

        template<class Record>
        struct has_csv_header<Record, csv::void_t<decltype(Record::csv_header())>>
            : std::true_type {};

#ifdef CSV_HAS_REFLECTION
        template<class Record, bool ForcePrivate, class Fn, size_t... I>
        void for_each_reflected_field(const Record& record, Fn& fn, std::index_sequence<I...>) {
            static_assert((member_access_allowed<Record, ForcePrivate, mapped_members<Record>[I]>() && ...),
                "Serializing a non-public member requires [[=csv::Reflectable]], "
                "CSV_ALLOW_PRIVATE, or ForcePrivate=true.");
            (void)std::initializer_list<int>{
                (fn(record.[:mapped_members<Record>[I]:]), 0)... };
        }

        template<class Record, bool ForcePrivate, class Fn, size_t... I>
        void for_each_reflected_header(Fn& fn, std::index_sequence<I...>) {
            static_assert((member_access_allowed<Record, ForcePrivate, mapped_members<Record>[I]>() && ...),
                "Serializing a non-public member requires [[=csv::Reflectable]], "
                "CSV_ALLOW_PRIVATE, or ForcePrivate=true.");
            (void)std::initializer_list<int>{
                (fn(reflected_column_name<mapped_members<Record>[I]>()), 0)... };
        }
#endif

        template<class Record, bool ForcePrivate = false>
        constexpr bool supports_record_write() {
#ifdef CSV_HAS_REFLECTION
            if constexpr (uses_record_write_factory<Record>()) {
                return true;
            } else if constexpr (has_record_traits<Record>::value) {
                return true;
            } else if constexpr (!std::is_class_v<Record> || !requires { sizeof(Record); }) {
                return false;
            } else {
                // Public members only by default; a private member is serialized
                // only when the record opts in (same gate as reading).
                return has_reflected_record_columns<Record, ForcePrivate>(
                    std::make_index_sequence<mapped_members<Record>.size()>{});
            }
#else
            return std::is_class<Record>::value &&
                (has_record_traits<Record>::value || uses_record_write_factory<Record>()) &&
                !ForcePrivate;
#endif
        }

        // Visit each mapped field value of `record` in binding order.
        template<class Record, bool ForcePrivate = false, class Fn>
        void for_each_record_field(const Record& record, Fn&& fn) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!has_record_traits<Record>::value &&
                !uses_record_write_factory<Record>()) {
                for_each_reflected_field<Record, ForcePrivate>(record, fn,
                    std::make_index_sequence<mapped_members<Record>.size()>{});
            } else
#endif
            {
                record_traits<Record>::columns(
                    RecordFieldVisitor<Record, typename std::decay<Fn>::type>{record, fn});
            }
        }

        template<class Record, bool ForcePrivate>
        constexpr bool record_write_has_header_impl(std::true_type) {
            return has_csv_header<Record>::value;
        }

        template<class Record, bool ForcePrivate>
        constexpr bool record_write_has_header_impl(std::false_type) {
            return supports_record_write<Record, ForcePrivate>();
        }

        // Whether serialization can emit a header row for Record.
        template<class Record, bool ForcePrivate = false>
        constexpr bool record_write_has_header() {
            return record_write_has_header_impl<Record, ForcePrivate>(
                std::integral_constant<bool, uses_record_write_factory<Record>()>());
        }

        template<class Record, bool ForcePrivate, class Fn>
        void for_each_record_header_impl(Fn& fn, std::true_type) {
            // A factory record carries headers only via a static csv_header().
            for (csv::string_view name : Record::csv_header()) fn(name);
        }

        template<class Record, bool ForcePrivate, class Fn>
        void for_each_record_header_impl(Fn& fn, std::false_type) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!has_record_traits<Record>::value) {
                for_each_reflected_header<Record, ForcePrivate>(fn,
                    std::make_index_sequence<mapped_members<Record>.size()>{});
            } else
#endif
            {
                record_traits<Record>::columns(
                    RecordHeaderVisitor<typename std::decay<Fn>::type>{fn});
            }
        }

        // Visit each mapped header of `Record` in binding order.
        template<class Record, bool ForcePrivate = false, class Fn>
        void for_each_record_header(Fn&& fn) {
            for_each_record_header_impl<Record, ForcePrivate>(fn,
                std::integral_constant<bool, uses_record_write_factory<Record>()>());
        }
    }
}
