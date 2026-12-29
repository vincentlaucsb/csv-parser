/** @file
 *  @brief Visit a record mapping in declaration or customization order.
 */
#pragma once
#include "traits.hpp"
#include <initializer_list>

namespace csv { namespace internals { namespace reflection {
#ifdef CSV_HAS_REFLECTION
    // Expand members once per operation. Only the reader builds owning
    // column selectors. Writers splice values or static names directly.
    // These visitors contain only references. Passing the binder directly
    // keeps GCC from outlining an extra reflected setup function.
    template<class Record, bool ForcePrivate, bool BindColumns, class Visitor, size_t... I>
    void visit_reflected(Visitor visitor, std::index_sequence<I...>) {
        static_assert((member_access_allowed<Record, ForcePrivate, mapped_members<Record>[I]>() && ...),
            "A non-public member requires [[=csv::Reflectable]], CSV_ALLOW_PRIVATE, or ForcePrivate=true.");
        if constexpr (BindColumns) {
            visitor(column(reflected_column_name<mapped_members<Record>[I]>(),
                &[:mapped_members<Record>[I]:])...);
        } else {
            visitor.template reflected<mapped_members<Record>[I]...>();
        }
    }
#endif

    template<class Record, bool ForcePrivate, bool BindColumns = false, class Visitor>
    void visit_columns(Visitor&& visitor) {
#ifdef CSV_HAS_REFLECTION
        if constexpr (!has_record_traits<Record>::value) {
            visit_reflected<Record, ForcePrivate, BindColumns>(visitor,
                std::make_index_sequence<mapped_members<Record>.size()>{});
        } else
#endif
        {
            // Readers have always passed a named binder and writers a
            // temporary. Preserve that distinction for overloaded traits.
            record_traits<Record>::columns(std::forward<Visitor>(visitor));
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
    // It reuses the user's columns() declaration in its original order.
    template<class Record, class Fn>
    struct RecordFieldVisitor {
        const Record& record;
        Fn& fn;

        template<class... Owner, class... T>
        void operator()(const RecordColumn<Owner, T>&... columns) const {
            // Fold over the columns, emitting each member value in order.
            (void)std::initializer_list<int>{ (fn(record.*columns.member), 0)... };
        }

#ifdef CSV_HAS_REFLECTION
        template<std::meta::info... Members>
        void reflected() const {
            (static_cast<void>(fn(record.[:Members:])), ...);
        }
#endif
    };

    template<class Fn>
    struct RecordHeaderVisitor {
        Fn& fn;
        bool& all_named;

        template<class... Owner, class... T>
        void operator()(const RecordColumn<Owner, T>&... columns) const {
            // Check the entire binding before emitting even the first name.
            for (bool named : std::initializer_list<bool>{columns.selection.named...}) {
                if (!named) {
                    all_named = false;
                    return;
                }
            }
            (void)std::initializer_list<int>{ (fn(csv::string_view(columns.selection.name)), 0)... };
        }

#ifdef CSV_HAS_REFLECTION
        template<std::meta::info... Members>
        void reflected() const {
            (static_cast<void>(fn(reflected_column_name<Members>())), ...);
        }
#endif
    };

    template<class Record, bool ForcePrivate, class Fn>
    void for_each_record_field(const Record& record, Fn& fn) {
        visit_columns<Record, ForcePrivate>(RecordFieldVisitor<Record, Fn>{record, fn});
    }

    template<class Record, bool ForcePrivate, class Fn>
    bool for_each_record_header_impl(Fn& fn, std::true_type) {
        // A factory record carries headers only via a static csv_header().
        for (csv::string_view name : Record::csv_header()) fn(name);
        return true;
    }

    template<class Record, bool ForcePrivate, class Fn>
    bool for_each_record_header_impl(Fn& fn, std::false_type) {
        bool all_named = true;
        visit_columns<Record, ForcePrivate>(RecordHeaderVisitor<Fn>{fn, all_named});
        return all_named;
    }

    // Return false without visiting any names for a positional mapping.
    template<class Record, bool ForcePrivate = false, class Fn>
    bool for_each_record_header(Fn&& fn) {
        return for_each_record_header_impl<Record, ForcePrivate>(fn,
            std::integral_constant<bool, uses_record_write_factory<Record>()>());
    }
}}}
