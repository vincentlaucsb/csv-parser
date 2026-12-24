/** @file
 *  @brief Record descriptors, customization points and eligibility.
 */
#pragma once
#include "metadata.hpp"
#include <chrono>
#include <string>
#include <utility>

namespace csv {
    class CSVRow;
    struct CSVError;

    /** Specialize for a record read directly by CSVReader.
     *
     *  Define `template<class Bind> static void columns(Bind bind)` and call
     *  `bind(csv::column("header", &Record::member), ...)` once. A zero-based
     *  physical column index can replace a header name. Members omitted from
     *  the mapping keep their current values.
     */
    template<class Record> struct record_traits;

    namespace internals {
        struct ColNames;

        // These types appear in the return types of the public column
        // helpers. Keep their original namespace and representation.
        struct ColumnSelection {
            size_t index;
            std::string name;
            bool named;

            inline bool resolve(const ColNames& schema, size_t& physical, CSVError& error) const;
        };

        template<class Record, class T>
        struct RecordColumn {
            ColumnSelection selection;
            T Record::*member;
        };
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

    namespace internals { namespace reflection {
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

        // A record owning its serialization with a static factory, symmetric to
        // from_csv_row. It returns the ordered fields; an optional csv_header()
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
#endif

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

        // Whether serialization can emit a header row for Record.
        template<class Record, bool ForcePrivate = false>
        constexpr bool record_write_has_header() {
            return uses_record_write_factory<Record>() ? has_csv_header<Record>::value
                : supports_record_write<Record, ForcePrivate>();
        }
    }}

    namespace internals {
        using reflection::supports_record_read;
        using reflection::supports_record_write;
        using reflection::uses_record_factory;
    }
}
