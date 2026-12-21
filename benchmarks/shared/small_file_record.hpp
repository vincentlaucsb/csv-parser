#pragma once

#include <csv.hpp>

struct Record {
    int c0, c1, c2;
};

template<>
struct csv::record_traits<Record> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("c0", &Record::c0), csv::column("c1", &Record::c1), csv::column("c2", &Record::c2));
    }
};
