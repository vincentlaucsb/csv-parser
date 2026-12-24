/** @file
 *  @brief Compile-time member discovery and public reflection annotations.
 */
#pragma once
#include "../common.hpp"
#include <string>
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

    namespace internals { namespace reflection {
        // Whether a record may expose non-public members for reading or writing.
        // ForcePrivate is the call-site override: a reader entry point can grant
        // access for one read of a type the caller does not own and cannot annotate.
        template<class Record, bool ForcePrivate = false>
        consteval bool record_allows_private() {
#ifdef CSV_ALLOW_PRIVATE
            return true;
#else
            return ForcePrivate || !std::meta::annotations_of_with_type(
                ^^Record, ^^ReflectableAnnotation).empty();
#endif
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

        // The subset of a record's members that reflected mapping binds:
        // every data member except those marked [[=csv::Transient]].
        template<class Record>
        consteval std::vector<std::meta::info> collect_mapped_members() {
            std::vector<std::meta::info> kept;
            for (auto member : std::meta::nonstatic_data_members_of(
                ^^Record, std::meta::access_context::unchecked()))
                if (!is_transient_member(member)) kept.push_back(member);
            return kept;
        }

        template<class Record>
        inline constexpr auto mapped_members =
            std::define_static_array(collect_mapped_members<Record>());
    }}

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
