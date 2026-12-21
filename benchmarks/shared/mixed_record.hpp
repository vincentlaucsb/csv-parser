#pragma once

#include <csv.hpp>

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>

using Time = std::chrono::time_point<std::chrono::system_clock, std::chrono::milliseconds>;

struct Mixed {
    int id;
    unsigned units;
    float rate;
    double price;
    long double total;
    bool active;
    Time at;
    std::chrono::hours day;
    std::string note;
    int balance;
};

template<>
struct csv::record_traits<Mixed> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("id", &Mixed::id), csv::column("units", &Mixed::units),
            csv::column("rate", &Mixed::rate), csv::column("price", &Mixed::price),
            csv::column("total", &Mixed::total), csv::column("active", &Mixed::active),
            csv::column("at", &Mixed::at), csv::column("day", &Mixed::day),
            csv::column("note", &Mixed::note), csv::column("balance", &Mixed::balance));
    }
};

inline bool verify_mixed(const Mixed& row, int i, bool allow_adjacent_price = false) {
    const double price = -i - 0.125;
    const bool valid_price = row.price == price ||
        (allow_adjacent_price && row.price == std::nextafter(price, row.price));
    if (row.id != i || row.units != unsigned(i + 10) || row.rate != i + 0.25f ||
        !valid_price || row.total != i * 100.0L || row.active != (i % 2 == 1) ||
        row.at.time_since_epoch().count() != 1000 * (i % 60) + 123 || row.day.count() != 24 * (i % 28) ||
        row.note != "row" + std::to_string(i) || row.balance != -i)
        throw std::runtime_error("Unexpected mixed record");
    return row.price == price;
}
