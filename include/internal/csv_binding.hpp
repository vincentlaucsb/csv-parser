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

    namespace internals {
        template<class T>
        struct ColumnBinding {
            size_t index;
            T* destination;
            std::string name;
            bool named;
        };

        template<class T> T& binding_target(T*);
        template<class T> T& binding_target(ColumnBinding<T>*);
        template<class T> T& binding_target(const ColumnBinding<T>*);

        template<class... Args>
        using binding_for = CSVBinding<typename std::remove_reference<decltype(binding_target(
            static_cast<typename std::remove_reference<Args>::type*>(nullptr)))>::type...>;

        template<class T>
        using staged_value = typename std::conditional<std::is_same<T, csv::string_view>::value,
            std::string, T>::type;

        template<class T>
        CSVConversionError stage_bound_value(csv::string_view text, T& value) {
            return convert_field_span(text, value);
        }

        inline CSVConversionError stage_bound_value(csv::string_view text, std::string& value) {
            value.assign(text.empty() ? "" : text.data(), text.size());
            return CSVConversionError::None;
        }

        template<class T>
        void commit_bound_value(T& destination, T& value, std::string*&) {
            destination = value;
        }

        inline void commit_bound_value(std::string& destination, std::string& value,
            std::string*&) {
            destination.swap(value);
        }

        inline void commit_bound_value(csv::string_view& destination, std::string& value,
            std::string*& published) {
            auto& storage = *published++;
            storage.swap(value);
            destination = csv::string_view(storage.data(), storage.size());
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
        return { index, std::addressof(destination), {}, false };
    }

    /** Select a column by name according to the reader's column-name policy. */
    template<class T>
    internals::ColumnBinding<T> column(csv::string_view name, T& destination) {
        return { 0, std::addressof(destination),
            name.empty() ? std::string() : std::string(name.data(), name.size()), true };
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

        struct Record {
            std::tuple<internals::staged_value<T>...> values{};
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
            index = descriptor.index;
            if (descriptor.named) {
                const int found = schema.index_of(descriptor.name);
                if (found == CSV_NOT_FOUND)
                    return internals::fail(error, CSVErrorCode::ColumnNotFound,
                        internals::make_prefixed_message(internals::ERROR_COLUMN_NOT_FOUND, descriptor.name));
                index = static_cast<size_t>(found);
            }
            destination = descriptor.destination;
            return true;
        }

        template<class Value>
        static bool resolve_column(const internals::ColNames&, CSVError&,
            size_t position, size_t& index, Value*& destination, Value& value) {
            index = position;
            destination = std::addressof(value);
            return true;
        }

        internals::parser::BoundRowSink serial_sink() noexcept {
            return { plan_->columns, this, &begin_serial_row, &stage_serial_field, &end_serial_row };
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

        bool convert_ordinary(size_t record, const CSVRow& row, CSVError& error) {
            plan_->begin(staged_);
            staged_.width = row.size();
            const auto& columns = plan_->columns;
            for (size_t slot = 0; slot < columns.size() && columns[slot] < row.size(); ++slot)
                plan_->field(staged_, slot, row.get_field(columns[slot]));
            return commit(record, staged_, error);
        }

        bool commit(size_t record, Record& row, CSVError& error) {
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

            constexpr size_t views = internals::bound_view_count(static_cast<std::tuple<T...>*>(nullptr));
            // Heap storage keeps the strings' inline buffers stable when the binding moves.
            if (views && !published_) published_.reset(new std::string[views]);
            auto* storage = published_.get();
            publish<0>(row, storage);
            return true;
        }

        template<size_t I>
        typename std::enable_if<I == sizeof...(T)>::type
        publish(Record&, std::string*&) {}

        template<size_t I>
        CSV_FORCE_INLINE typename std::enable_if<I < sizeof...(T)>::type
        publish(Record& row, std::string*& storage) {
            internals::commit_bound_value(*std::get<I>(destinations_), std::get<I>(row.values), storage);
            publish<I + 1>(row, storage);
        }

        internals::ColNamesPtr schema_;
        std::shared_ptr<const Plan> plan_;
        std::array<size_t, sizeof...(T)> indices_{};
        std::tuple<T*...> destinations_{};
        std::unique_ptr<std::string[]> published_;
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
}
