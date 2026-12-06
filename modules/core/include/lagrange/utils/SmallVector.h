// Source: https://github.com/KonanM/small_vector
// SPDX-License-Identifier: Unlicense
//
// This file has been modified by Adobe.
//
// All modifications are Copyright 2022 Adobe.

#pragma once

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <type_traits>
#include <vector>

namespace lagrange {

/// @cond LA_INTERNAL_DOCS

///
/// Allocator that uses the stack upto a maximum size, and the heap beyond that.
///
/// @note       From https://github.com/KonanM/small_vector, renamed and formatted to be consistent
///             with Lagrange conventions. Includes the fix from
///             https://github.com/KonanM/small_vector/pull/5: copies and moves borrow the small
///             buffer of the original allocator, and must not outlive it.
///
/// @warning    This allocator class is meant to be used only with `SmallVector<>`. When used
///             otherwise, it may lead to dangling pointers.
///
/// @tparam     T            Type of elements allocated by this allocator.
/// @tparam     MaxSize      Maximum number of elements that can be stored in the small buffer.
/// @tparam     NonReboundT  Dummy type used to prevent rebinding to other types.
///
template <typename T, std::size_t MaxSize = 8, typename NonReboundT = T>
struct SmallBufferAllocator
{
    alignas(alignof(T)) std::byte m_small_buffer[MaxSize * sizeof(T)];
    std::byte* m_small_buffer_ptr = m_small_buffer;
    std::allocator<T> m_alloc{};
    bool m_small_buffer_used = false;
    bool* m_small_buffer_used_ptr = &m_small_buffer_used;

    using value_type = T;
    // we have to set these three values, as they are responsible for the correct handling of the
    // move assignment operator
    using propagate_on_container_move_assignment = std::false_type;
    using propagate_on_container_swap = std::false_type;
    using is_always_equal = std::false_type;

    template <class U>
    struct rebind
    {
        typedef SmallBufferAllocator<U, MaxSize, NonReboundT> other;
    };

    constexpr SmallBufferAllocator() noexcept = default;
    template <class U>
    constexpr SmallBufferAllocator(
        const SmallBufferAllocator<U, MaxSize, NonReboundT>& other) noexcept
        : m_small_buffer_ptr(other.m_small_buffer_ptr)
        , m_small_buffer_used_ptr(other.m_small_buffer_used_ptr)
    {}
    // don't copy the small buffer for the copy/move constructors, as the copying is done through
    // the vector
    constexpr SmallBufferAllocator(const SmallBufferAllocator& other) noexcept
        : m_small_buffer_ptr(other.m_small_buffer_ptr)
        , m_small_buffer_used_ptr(other.m_small_buffer_used_ptr)
    {}
    constexpr SmallBufferAllocator& operator=(const SmallBufferAllocator& other) noexcept
    {
        m_small_buffer_ptr = other.m_small_buffer_ptr;
        m_small_buffer_used_ptr = other.m_small_buffer_used_ptr;
        return *this;
    }
    constexpr SmallBufferAllocator(SmallBufferAllocator&& other) noexcept
        : m_small_buffer_ptr(other.m_small_buffer_ptr)
        , m_small_buffer_used_ptr(other.m_small_buffer_used_ptr)
    {}
    constexpr SmallBufferAllocator& operator=(SmallBufferAllocator&& other) noexcept
    {
        m_small_buffer_ptr = other.m_small_buffer_ptr;
        m_small_buffer_used_ptr = other.m_small_buffer_used_ptr;
        return *this;
    }

    constexpr T* allocate(const std::size_t n)
    {
        // when the allocator was rebound we don't want to use the small buffer
        if constexpr (std::is_same<T, NonReboundT>::value) {
            if (n <= MaxSize && !*m_small_buffer_used_ptr) {
                *m_small_buffer_used_ptr = true;
                // as long as we use less memory than the small buffer, we return a pointer to it
                return reinterpret_cast<T*>(m_small_buffer_ptr);
            }
        }
        // otherwise use the default allocator
        return m_alloc.allocate(n);
    }
    constexpr void deallocate(T* p, const std::size_t n)
    {
        // Check the owned buffer explicitly: GCC 14 with TSan can otherwise report a false
        // -Wfree-nonheap-object warning after inlining vector's reallocation guards.
        if (m_small_buffer == reinterpret_cast<std::byte*>(p) ||
            m_small_buffer_ptr == reinterpret_cast<std::byte*>(p))
            *m_small_buffer_used_ptr = false;
        else
            m_alloc.deallocate(p, n);
    }
    // according to the C++ standard when propagate_on_container_move_assignment is set to false,
    // the comparison operators are used to check if two allocators are equal. When they are not, an
    // element wise move is done instead of just taking over the memory. For our implementation this
    // means the comparision has to return false, when the small buffer is active (unless both
    // allocators share the same small buffer)
    friend constexpr bool operator==(
        const SmallBufferAllocator& lhs,
        const SmallBufferAllocator& rhs)
    {
        return lhs.m_small_buffer_ptr == rhs.m_small_buffer_ptr ||
               (!*lhs.m_small_buffer_used_ptr && !*rhs.m_small_buffer_used_ptr);
    }
    friend constexpr bool operator!=(
        const SmallBufferAllocator& lhs,
        const SmallBufferAllocator& rhs)
    {
        return !(lhs == rhs);
    }
};

/// @endcond

///
/// @addtogroup group-utils
/// @{

///
/// Hybrid vector that uses the stack upto a maximum size, and the heap beyond that. This class is
/// derived from `std::vector<>`, so any public method available for a `std::vector<>` can be used
/// here.
///
/// @tparam     T     Value type.
/// @tparam     N     Maximum size.
///
/// @note       From https://github.com/KonanM/small_vector, renamed and formatted to be consistent
///             with Lagrange conventions.
///
template <typename T, std::size_t N = 8>
class SmallVector : public std::vector<T, SmallBufferAllocator<T, N>>
{
private:
    using vectorT = std::vector<T, SmallBufferAllocator<T, N>>;

public:
    // default initialize with the small buffer size
    constexpr SmallVector() noexcept { vectorT::reserve(N); }
    SmallVector(const SmallVector& other)
        : SmallVector()
    {
        vectorT::reserve(other.size());
        for (const auto& value : other) vectorT::emplace_back(value);
    }
    SmallVector& operator=(const SmallVector&) = default;
    SmallVector(SmallVector&& other) noexcept(std::is_nothrow_move_constructible<T>::value)
    {
        if (other.size() <= N) vectorT::reserve(N);
        vectorT::operator=(std::move(other));
    }
    // not noexcept: when other uses its small buffer, the elements are moved one by one, which may
    // require an allocation
    SmallVector& operator=(SmallVector&& other)
    {
        if (other.size() <= N) vectorT::reserve(N);
        vectorT::operator=(std::move(other));
        return *this;
    }
    // use the default constructor first to reserve then construct the values
    explicit SmallVector(std::size_t count)
        : SmallVector()
    {
        vectorT::resize(count);
    }
    SmallVector(std::size_t count, const T& value)
        : SmallVector()
    {
        vectorT::assign(count, value);
    }
    template <class InputIt>
    SmallVector(InputIt first, InputIt last)
        : SmallVector()
    {
        vectorT::insert(vectorT::begin(), first, last);
    }
    SmallVector(std::initializer_list<T> init)
        : SmallVector()
    {
        vectorT::insert(vectorT::begin(), init);
    }
    // swapping the underlying vectors would exchange pointers to each other's small buffer, so we
    // swap through moves instead
    void swap(SmallVector& other)
    {
        SmallVector tmp(std::move(*this));
        *this = std::move(other);
        other = std::move(tmp);
    }
    friend void swap(SmallVector& a, SmallVector& b) { a.swap(b); }
};

/// @}

} // namespace lagrange
