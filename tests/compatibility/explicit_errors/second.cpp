#include "csv.hpp"
#include <deque>
#include <iterator>
#include <sstream>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(CSV_TEST_EXPECT_REFLECTION) && !defined(CSV_HAS_REFLECTION)
#error "The C++26 consumer must exercise CSV reflection."
#endif

namespace {
    struct TradeSymbol {
        std::string symbol;
    };

    struct ExplicitTrade : TradeSymbol {
        int quantity;
        double price;
    };

#ifdef CSV_HAS_REFLECTION
    struct ReflectedTrade {
        std::string symbol;
        int quantity;
        double price;
    };

    struct CSVRowWithMetadata : csv::CSVRow {
        int quantity = -1;
    };

    struct CSVRowStorage {
        csv::CSVRow row;
    };

    struct ConvertibleCSVRow : private CSVRowStorage {
        int quantity = -1;
        operator csv::CSVRow&() { return row; }
    };

    struct ExplicitCSVRow : CSVRowWithMetadata {};
#endif
}

template<>
struct csv::record_traits<ExplicitTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &ExplicitTrade::symbol),
            csv::column(0, &ExplicitTrade::quantity),
            csv::column("price", &ExplicitTrade::price));
    }
};

#ifdef CSV_HAS_REFLECTION
template<>
struct csv::record_traits<ExplicitCSVRow> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("quantity", &ExplicitCSVRow::quantity));
    }
};
#endif

namespace {
    template<class T, class Reader = csv::CSVReader>
    auto has_typed_read(int) -> decltype(std::declval<Reader&>().read_row(std::declval<T&>()),
        std::true_type());
    template<class>
    std::false_type has_typed_read(...);

    template<class T, class Reader = csv::CSVReader>
    auto has_typed_range(int) -> decltype(std::declval<Reader&>().template rows<T>(),
        std::true_type());
    template<class>
    std::false_type has_typed_range(...);

    static_assert(decltype(has_typed_read<ExplicitTrade>(0))::value == static_cast<bool>(CSV_EXCEPTIONS_ENABLED),
        "Throwing typed reads must follow the compiler exception mode.");
    static_assert(decltype(has_typed_range<ExplicitTrade>(0))::value == static_cast<bool>(CSV_EXCEPTIONS_ENABLED),
        "Typed iteration must surface failures when it is available.");

    const char trade_input[] = "quantity,price,symbol,ticker\n"
        "12,8.75,reflected first,explicit first\n30,16.25,reflected second,explicit second\n";

#ifdef CSV_HAS_REFLECTION
    template<class Record>
    bool check_ordinary_row_overload() {
        csv::CSVError error;
        std::istringstream input(trade_input);
        auto reader = csv::CSVReader::try_open(input, error);
        Record row;
        if (!reader || error || !reader->try_read_row(row, error) || error || row.quantity != -1)
            return false;
        csv::CSVRow& ordinary = row;
        return ordinary.try_field("quantity", error).get_sv() == "12" && !error;
    }
#endif

    template<class Record>
    bool check_typed_read(const char* first_symbol, const char* second_symbol) {
        csv::CSVError error;
        std::istringstream input(trade_input);
        auto reader = csv::CSVReader::try_open(input, error);
        if (!reader || error) return false;
        Record first{};
        Record second{};
        if (!reader->try_read_row(first, error) || error) return false;
        if (!reader->try_read_row(second, error) || error) return false;
        if (reader->try_read_row(second, error) || error) return false;
        return first.symbol == first_symbol && first.quantity == 12 && first.price == 8.75
            && second.symbol == second_symbol && second.quantity == 30 && second.price == 16.25;
    }

#if CSV_EXCEPTIONS_ENABLED
    template<class Container>
    bool check_typed_range(const char* first_symbol, const char* second_symbol) {
        Container trades;
        {
            std::istringstream input(trade_input);
            csv::CSVReader reader(input);
            auto rows = reader.rows<typename Container::value_type>();
            using Iterator = decltype(rows.begin());
            static_assert(std::is_same<typename std::iterator_traits<Iterator>::iterator_category,
                std::input_iterator_tag>::value, "Typed reading is single-pass.");
            trades = Container(rows.begin(), rows.end());
        }
        return trades.size() == 2 && trades[0].symbol == first_symbol && trades[0].quantity == 12
            && trades[0].price == 8.75 && trades[1].symbol == second_symbol && trades[1].quantity == 30
            && trades[1].price == 16.25;
    }
#endif
}

// A second consumer catches ODR errors in generated headers and keeps the
// compatibility check independent of Catch2's C++14 requirement.
int csv_error_second_tu() {
    csv::CSVError error;
    std::istringstream input("left,right\n3,7\n");
    auto reader = csv::CSVReader::try_open(input, error);
    if (!reader || error) return 10;
    if (!reader->try_has_next_row(error) || error) return 20;
    csv::CSVRow row;
    if (!reader->try_read_row(row, error) || error) return 11;
    auto field = row.try_field("right", error);
    int value = 0;
    if (error || !field.try_get(value) || value != 7) return 12;
    if (reader->try_has_next_row(error) || error) return 21;
    if (reader->try_read_row(row, error) || error) return 13;
    // Exercise the out-of-line classifier/type-inference path in the exact
    // consumer standard, independently of Catch2's C++14 minimum.
    std::istringstream typed("left,right\n3,7\n");
    auto types = csv::try_csv_data_types(typed, error);
    if (error || types.size() != 2
        || types["left"] != csv::DataType::CSV_INT8) return 17;
    std::istringstream short_input("left,right\n3\n");
    csv::CSVFormat format;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    auto short_reader = csv::CSVReader::try_open(short_input, error, format);
    if (!short_reader || error) return 18;
    types = csv::try_csv_data_types(*short_reader, error);
    if (!types.empty() || error.code != csv::CSVErrorCode::IndexOutOfBounds) return 19;

    // Both headers are present so this also checks that explicit traits win over reflection.
    if (!check_typed_read<ExplicitTrade>("explicit first", "explicit second")) return 30;
#if CSV_EXCEPTIONS_ENABLED
    if (!check_typed_range<std::vector<ExplicitTrade>>("explicit first", "explicit second")) return 31;
    if (!check_typed_range<std::deque<ExplicitTrade>>("explicit first", "explicit second")) return 32;
#endif
#ifdef CSV_HAS_REFLECTION
    if (!check_typed_read<ReflectedTrade>("reflected first", "reflected second")) return 33;
    if (!check_ordinary_row_overload<CSVRowWithMetadata>()) return 39;
    if (!check_ordinary_row_overload<ConvertibleCSVRow>()) return 40;
    {
        std::istringstream explicit_input(trade_input);
        auto explicit_reader = csv::CSVReader::try_open(explicit_input, error);
        ExplicitCSVRow explicit_row;
        if (!explicit_reader || error || !explicit_reader->try_read_row(explicit_row, error)
            || error || explicit_row.quantity != 12) return 41;
    }
#if CSV_EXCEPTIONS_ENABLED
    if (!check_typed_range<std::vector<ReflectedTrade>>("reflected first", "reflected second")) return 34;
    if (!check_typed_range<std::deque<ReflectedTrade>>("reflected first", "reflected second")) return 35;
#endif
#endif
#if CSV_EXCEPTIONS_ENABLED
    {
        std::istringstream input_rows("left,right\n3,7\n5,9\n");
        csv::CSVReader ordinary_reader(input_rows);
        auto rows = ordinary_reader.rows();
        csv::CSVReader::iterator position = rows.begin();
        if (position == ordinary_reader.end()) return 36;
        const auto first = position++;
        if (position == ordinary_reader.end()
            || first->try_field("right", error).get_sv() != "7" || error
            || position->try_field("right", error).get_sv() != "9" || error) return 37;
        if (++position != ordinary_reader.end()) return 38;
    }
#endif
    return 0;
}
