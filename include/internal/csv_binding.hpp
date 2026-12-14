/** @file
 *  @brief Reusable column bindings for CSVReader.
 */
#pragma once
#include "csv_row.hpp"
#include "parser/bound_row.hpp"
#include <algorithm>
#include <array>
#include <memory>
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

        constexpr size_t bound_view_count(std::tuple<>*) { return 0; }

        template<class First, class... Rest>
        constexpr size_t bound_view_count(std::tuple<First, Rest...>*) {
            return std::is_same<First, csv::string_view>::value +
                bound_view_count(static_cast<std::tuple<Rest...>*>(nullptr));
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

        static constexpr size_t view_count = internals::bound_view_count(static_cast<std::tuple<T...>*>(nullptr));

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

            void configure(const std::array<size_t, sizeof...(T)>& indices) {
                columns.assign(indices.begin(), indices.end());
                std::sort(columns.begin(), columns.end());
                columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
                heads.fill(sizeof...(T));
                // Each physical slot links its destinations in binding argument order.
                for (size_t i = indices.size(); i != 0;) {
                    --i;
                    const size_t slot = static_cast<size_t>(
                        std::lower_bound(columns.begin(), columns.end(), indices[i]) - columns.begin());
                    next[i] = heads[slot];
                    heads[slot] = i;
                }
            }
        };

        bool matches(const internals::ColNamesPtr& schema) const noexcept {
            return schema_ && schema_ == schema;
        }

        template<class... Args>
        bool configure(const internals::ColNamesPtr& schema, CSVError& error, Args&&... args) {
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
            plan.configure(candidate.indices_);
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
            return { plan_->columns, staged_.backing(), this, &begin_serial_row, &stage_serial_field, &end_serial_row };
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
                // Ordinary lookahead already realized quotes in RawCSVData.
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

        template<std::meta::info Member, class... Renames>
        csv::string_view reflected_column_name(const Renames&... renames) {
            static_assert((0 + ... + (Member == Renames::first_type::value)) <= 1,
                "A reflected member can be renamed only once.");
            csv::string_view name = std::meta::identifier_of(Member);
            ((Member == Renames::first_type::value ? (void)(name = renames.second) : (void)0), ...);
            return name;
        }

        template<std::meta::info Member, class Record, class... Renames>
        auto reflected_column(Record& record, const Renames&... renames) {
            static_assert(std::meta::is_public(Member) && !std::meta::is_bit_field(Member),
                "Reflected destinations must be public members that are not bit-fields.");
            return column(reflected_column_name<Member>(renames...), record.[:Member:]);
        }

        template<class Reader, class Record, size_t... I, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            std::index_sequence<I...>, const Renames&... renames) {
            static_assert(((std::meta::parent_of(Renames::first_type::value) == ^^Record) && ...),
                "Every rename must refer to a direct member of the bound record type.");
            return reader.try_bind_columns(error,
                reflected_column<reflected_members<Record>[I]>(record, renames...)...);
        }

        template<class Reader, class Record, class... Renames>
        auto bind_reflected_columns(const Reader& reader, CSVError& error, Record& record,
            const Renames&... renames) {
            static_assert(std::is_class_v<Record> && !std::is_const_v<Record>,
                "A reflected record must be a mutable class or struct.");
            return bind_reflected_columns(reader, error, record,
                std::make_index_sequence<reflected_members<Record>.size()>{}, renames...);
        }

        template<std::meta::info Member>
        constexpr bool is_reflected_record_column() {
            using Value = typename [:std::meta::type_of(Member):];
            return std::meta::is_public(Member) && !std::meta::is_bit_field(Member) &&
                std::meta::has_identifier(Member) && is_record_column_value<Value>::value;
        }

        template<class Record, size_t... I>
        constexpr bool has_reflected_record_columns(std::index_sequence<I...>) {
            return sizeof...(I) != 0 &&
                (is_reflected_record_column<reflected_members<Record>[I]>() && ...);
        }

        template<class Record, class Bind, size_t... I>
        void bind_inferred_columns(Bind bind, std::index_sequence<I...>) {
            bind(column(reflected_column_name<reflected_members<Record>[I]>(),
                &[:reflected_members<Record>[I]:])...);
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
        template<class Record>
        constexpr bool supports_record_read() {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!std::is_class_v<Record> || std::is_const_v<Record> ||
                std::is_volatile_v<Record>) {
                return false;
            } else if constexpr (has_record_traits<Record>::value) {
                return true;
            } else if constexpr (!requires { sizeof(Record); }) {
                return false;
            } else if constexpr (std::is_convertible_v<Record&, CSVRow&>) {
                // Keep the ordinary CSVRow overload for callers already using it.
                return false;
            } else {
                return has_reflected_record_columns<Record>(
                    std::make_index_sequence<reflected_members<Record>.size()>{});
            }
#else
            return std::is_class<Record>::value && !std::is_const<Record>::value &&
                !std::is_volatile<Record>::value && has_record_traits<Record>::value;
#endif
        }

        template<class Record, class Bind>
        void bind_record_columns(Bind bind) {
#ifdef CSV_HAS_REFLECTION
            if constexpr (!has_record_traits<Record>::value) {
                bind_inferred_columns<Record>(bind,
                    std::make_index_sequence<reflected_members<Record>.size()>{});
            } else
#endif
            {
                record_traits<Record>::columns(bind);
            }
        }
    }
}
