#pragma once

#include <cstddef>
#include <iterator>
#include <memory>

#include "common.hpp"

namespace csv {
    namespace internals {
        // Both directions expose independent values. The concrete iterator
        // owns its span and defines indexing, shifts, distance and identity.
        template<class Derived, class Value>
        class value_iterator {
        public:
            using value_type = Value;
            using reference = Value;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::input_iterator_tag;
#ifdef CSV_HAS_CXX20
            using iterator_concept = std::random_access_iterator_tag;
#endif

            CSV_FORCE_INLINE reference operator*() const { return self()[0]; }

            Derived& operator++() noexcept { return self() += 1; }
            Derived& operator--() noexcept { return self() -= 1; }
            Derived operator++(int) noexcept {
                Derived previous = self();
                ++*this;
                return previous;
            }
            Derived operator--(int) noexcept {
                Derived previous = self();
                --*this;
                return previous;
            }
            Derived operator+(difference_type n) const noexcept {
                Derived result = self();
                result += n;
                return result;
            }
            Derived operator-(difference_type n) const noexcept {
                Derived result = self();
                result -= n;
                return result;
            }
            friend Derived operator+(difference_type n, const Derived& it) noexcept {
                return it + n;
            }
            difference_type operator-(const Derived& other) const noexcept {
                return self().distance_from(other);
            }

            bool operator!=(const Derived& other) const noexcept { return !(self() == other); }
            bool operator<(const Derived& other) const noexcept { return self() - other < 0; }
            bool operator>(const Derived& other) const noexcept { return other < self(); }
            bool operator<=(const Derived& other) const noexcept { return !(other < self()); }
            bool operator>=(const Derived& other) const noexcept { return !(self() < other); }

        protected:
            value_iterator() = default;

        private:
            Derived& self() noexcept { return static_cast<Derived&>(*this); }
            const Derived& self() const noexcept { return static_cast<const Derived&>(*this); }
        };

        template<typename Owner, typename Proxy, typename Accessor>
        class indexed_proxy_iterator {
        public:
            using value_type = Proxy;
            using difference_type = std::ptrdiff_t;
            using pointer = const Proxy*;
            using reference = const Proxy&;
            // Dereference borrows the iterator's own cache, not a stable
            // multipass reference. Keep standard dispatch input-only.
            // Direct position arithmetic remains available; legacy
            // std::distance is linear and negative std::advance and
            // reverse-iterator adaptation are unsupported.
            using iterator_category = std::input_iterator_tag;
#ifdef CSV_HAS_CXX20
            using iterator_concept = std::input_iterator_tag;
#endif

            indexed_proxy_iterator() = default;
            indexed_proxy_iterator(Owner* owner, size_t index, Accessor accessor = Accessor())
                : daddy(owner), index_(index), accessor_(accessor) {}

            CSV_FORCE_INLINE reference operator*() const {
                // A second read at the same position must see intervening edits.
                refresh(accessor_, 0);
                return cached_proxy_;
            }

            pointer operator->() const {
                return std::addressof(operator*());
            }

            indexed_proxy_iterator& operator++() { ++index_; return *this; }
            indexed_proxy_iterator& operator--() { --index_; return *this; }

            // The old position suffices. Copying a populated cell would
            // also copy its text and refresh the snapshot before use.
            indexed_proxy_iterator operator++(int) { return indexed_proxy_iterator(daddy, index_++, accessor_); }
            indexed_proxy_iterator operator--(int) { return indexed_proxy_iterator(daddy, index_--, accessor_); }

            indexed_proxy_iterator operator+(difference_type n) const {
                return indexed_proxy_iterator(daddy, static_cast<size_t>(index_ + n), accessor_);
            }

            indexed_proxy_iterator operator-(difference_type n) const {
                return indexed_proxy_iterator(daddy, static_cast<size_t>(index_ - n), accessor_);
            }

            difference_type operator-(const indexed_proxy_iterator& other) const {
                return static_cast<difference_type>(index_) - static_cast<difference_type>(other.index_);
            }

            bool operator==(const indexed_proxy_iterator& other) const {
                return daddy == other.daddy && index_ == other.index_;
            }

            bool operator!=(const indexed_proxy_iterator& other) const {
                return !(*this == other);
            }

        private:
            Owner* daddy = nullptr;
            size_t index_ = 0;
            Accessor accessor_;
            mutable Proxy cached_proxy_;

            // Populate expensive proxies in place when the accessor can do
            // so. A plain row proxy only needs a value assignment.
            template<class A>
            auto refresh(const A& access, int) const
                -> decltype(access.read_into(daddy, index_, cached_proxy_), void()) {
                access.read_into(daddy, index_, cached_proxy_);
            }

            void refresh(const Accessor& access, long) const {
                cached_proxy_ = access(daddy, index_);
            }
        };
    }
}
