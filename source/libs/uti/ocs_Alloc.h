#pragma once
/*___INFO__MARK_BEGIN_NEW__*/
/***************************************************************************
 *
 *  Copyright 2026 HPC-Gridware GmbH
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 *
 ***************************************************************************/
/*___INFO__MARK_END_NEW__*/

/** @file
 * @brief Allocation interface: C++ objects with create()/destroy(), C memory with c_alloc(), c_alloc_uninit(),
 *        c_realloc(), c_free() and c_ptr (CS-3105, CS-3531)
 *
 * C memory - blocks that are released with `free()`, exchanged with C code or kept in the C structures that are
 * not converted yet - is allocated only through the c_* functions. Out of memory and a byte size that does not
 * fit into `size_t` abort the process. Their use is restricted to the files of
 * `test/code_checks/c_alloc_allowlist.txt` (ctest check_c_alloc_sites), except for c_alloc() and c_ptr. New C++
 * code uses RAII: owning C++ types such as std::string, std::vector or std::unique_ptr.
 */

#include <cstddef>
#include <cstdlib>
#include <memory>
#include <type_traits>
#include <utility>

namespace ocs::uti {

void *c_calloc(size_t n, size_t size);

void *c_malloc(size_t n, size_t size);

void *c_realloc_bytes(void *p, size_t n, size_t size);

/**
 * @brief Allocate and value-initialise one object with `new` - the replacement for `malloc(sizeof(T))`
 *
 * Use it for every object that is owned by C++ code. Release it with destroy(), or hand it to a
 * `std::unique_ptr` right away.
 *
 * Without arguments the object is value-initialised with `new T()`. A type without a user-provided default
 * constructor (a plain struct, also one with default member initialisers) is zero-initialised first,
 * padding included, as with `calloc()`, and then gets its default member initialisers. For a class with a
 * user-provided default constructor that constructor runs instead; whatever it leaves uninitialised is
 * indeterminate, as with `new T`.
 *
 * With arguments, aggregates (plain structs without constructors) are initialised with braces,
 * `new T{args...}`, so a struct can be filled member by member, the members without an argument are
 * value-initialised and a narrowing conversion is a compile error. Classes with constructors are
 * initialised with parentheses, `new T(args...)`, like `std::make_unique()`, so an `std::initializer_list`
 * constructor does not take over a call that meant another constructor (`create<std::vector<int>>(3, 0)`
 * makes three elements, not two).
 *
 * Out of memory throws `std::bad_alloc`. Nobody catches it, so the process terminates, as c_alloc() aborts;
 * a `nullptr` check after the call is dead code.
 *
 * @tparam T type of the object, not an array type (see create_array())
 * @tparam Args types of the constructor or member arguments
 * @param args constructor arguments, or the members of an aggregate in declaration order
 * @return pointer to the new object, never `nullptr`
 */
template <typename T, typename... Args>
[[nodiscard]] T *
create(Args &&...args) {
   static_assert(!std::is_array_v<T>, "create() makes one object, use create_array() for an array");
   if constexpr (sizeof...(Args) == 0) {
      return new T();
   } else if constexpr (std::is_aggregate_v<T>) {
      return new T{std::forward<Args>(args)...};
   } else {
      return new T(std::forward<Args>(args)...);
   }
}

/**
 * @brief Allocate and value-initialise an array with `new[]` - the replacement for `calloc(n, sizeof(T))`
 *
 * Prefer `std::vector<T>`; this is for raw array members during the transition, the places that keep a
 * raw array pointer in a struct until they are converted. Every element is value-initialised (zero for
 * trivial types). Release the array with destroy_array(), never with destroy() or `free()`.
 *
 * Out of memory, or a byte size that does not fit into `size_t`, throws (`std::bad_alloc` or
 * `std::bad_array_new_length`).
 *
 * @tparam T element type
 * @param n number of elements; 0 gives a valid pointer to an empty array
 * @return pointer to the first element, never `nullptr`
 */
template <typename T>
[[nodiscard]] T *
create_array(const size_t n) {
   static_assert(!std::is_array_v<T>, "give the element type, not an array type");
   return new T[n]();
}

/**
 * @brief Destroy an object made with create() (or `new`) and set the pointer to `nullptr`
 *
 * The counterpart of c_free() for a C++ owned object: like c_free() it accepts `nullptr` and leaves the
 * pointer `nullptr`, so a second call or a later check of the pointer is safe. The destructor runs.
 * Never use it for memory from c_alloc(), c_alloc_uninit(), `malloc()` or `strdup()` - that is released
 * with c_free() or `free()`.
 *
 * Deleting through `void *` and deleting an incomplete type do not call the destructor, and deleting a
 * polymorphic object without a virtual destructor may not call the right one; all three are rejected at
 * compile time.
 *
 * @tparam T type of the object
 * @param p pointer to the object or `nullptr`; `nullptr` afterwards
 */
template <typename T>
void
destroy(T *&p) noexcept {
   static_assert(!std::is_void_v<T>, "destroy() of a void pointer does not run a destructor");
   static_assert(sizeof(T) > 0, "destroy() of an incomplete type does not run its destructor");
   static_assert(!std::is_polymorphic_v<T> || std::has_virtual_destructor_v<T>,
                 "destroy() of a polymorphic type needs a virtual destructor");
   delete p;
   p = nullptr;
}

/**
 * @brief Destroy an array made with create_array() (or `new[]`) and set the pointer to `nullptr`
 *
 * Like destroy(), for arrays: accepts `nullptr`, runs the destructor of every element and leaves the
 * pointer `nullptr`. An array of a polymorphic type must not be deleted through a base class pointer even
 * with a virtual destructor, so a polymorphic element type has to be `final`.
 *
 * @tparam T element type
 * @param p pointer to the first element or `nullptr`; `nullptr` afterwards
 */
template <typename T>
void
destroy_array(T *&p) noexcept {
   static_assert(!std::is_void_v<T>, "destroy_array() of a void pointer does not run a destructor");
   static_assert(sizeof(T) > 0, "destroy_array() of an incomplete type does not run its destructor");
   static_assert(!std::is_polymorphic_v<T> || std::is_final_v<T>,
                 "destroy_array() of a polymorphic type is only safe if the type is final");
   delete[] p;
   p = nullptr;
}

/**
 * @brief The types c_alloc(), c_alloc_uninit() and c_realloc() accept: no constructor and no destructor has to run
 *
 * Named, so that a module test can show which types c_alloc() rejects without a line that does not
 * compile.
 *
 * @tparam T type to check
 */
template <typename T>
concept c_allocatable = std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>;

/**
 * @brief Allocate zeroed C memory for `n` objects of a trivial type
 *
 * For structs that stay C-allocated for now: memory that is released with c_free() or `free()`, or that
 * is handed to C code that frees it. The type must be trivially default constructible and trivially
 * destructible, because no constructor and no destructor ever runs; a struct with a `std::string`,
 * `ElementPtr` or other owning member fails to compile and has to use create() instead.
 *
 * The memory comes from `calloc()`, so it is zero like the memory of `calloc()`, and large blocks come
 * zeroed from the system without being written. The byte size `n * sizeof(T)` is checked for overflow.
 * Out of memory and overflow abort the process. For a block that is written completely right away,
 * c_alloc_uninit() saves the zeroing.
 *
 * @tparam T trivial element type
 * @param n number of elements, default 1
 * @return pointer to `n` zeroed elements, `nullptr` for `n == 0`
 */
template <typename T>
[[nodiscard]] T *
c_alloc(const size_t n = 1) {
   static_assert(c_allocatable<T>, "c_alloc() runs no constructor and no destructor, use create() for this type");
   static_assert(alignof(T) <= alignof(std::max_align_t), "calloc() does not guarantee this alignment");
   return static_cast<T *>(c_calloc(n, sizeof(T)));
}

/**
 * @brief Allocate uninitialised C memory for `n` objects of a trivial type - `malloc()` that aborts
 *
 * For buffers that are written completely right after the allocation (copy and read targets, string
 * buffers, argument vectors), where the zeroing of c_alloc() would be wasted work. The content is
 * indeterminate, as with `malloc()`. Release the block with c_free() or `free()`, or hand it to code that
 * frees it. Byte blocks of a computed size are `c_alloc_uninit<char>(size)`.
 *
 * The byte size `n * sizeof(T)` is checked for overflow; out of memory and overflow abort the process.
 * The function adds no tracing and no initialisation to the `malloc()` call, so it is safe in code between
 * `fork()` and `exec()` wherever `malloc()` is.
 *
 * @tparam T trivial element type
 * @param n number of elements
 * @return pointer to `n` uninitialised elements, `nullptr` for `n == 0`
 */
template <typename T>
[[nodiscard]] T *
c_alloc_uninit(const size_t n) {
   static_assert(c_allocatable<T>,
                 "c_alloc_uninit() runs no constructor and no destructor, use create() for this type");
   static_assert(alignof(T) <= alignof(std::max_align_t), "malloc() does not guarantee this alignment");
   return static_cast<T *>(c_malloc(n, sizeof(T)));
}

/**
 * @brief Resize a C block to `n` objects of a trivial type - `realloc()` that aborts
 *
 * Grows or shrinks the block like `realloc()`: the first `min(old, n)` elements are kept, elements added
 * by growing are uninitialised. `p` may be `nullptr`, then a new block is allocated. `n == 0` releases the
 * block. The byte size `n * sizeof(T)` is checked for overflow; out of memory and overflow abort the
 * process, so the block is never lost behind a `nullptr` result that the caller would have to handle.
 *
 * @tparam T trivial element type
 * @param p pointer to the block from c_alloc(), c_alloc_uninit(), c_realloc() or `malloc()`, or `nullptr`;
 *          receives the new pointer
 * @param n new number of elements; 0 frees the block
 * @return the new pointer (also stored in `p`), `nullptr` for `n == 0`
 */
template <typename T>
T *
c_realloc(T *&p, const size_t n) {
   static_assert(c_allocatable<T>, "c_realloc() runs no constructor and no destructor, use std::vector for this type");
   static_assert(alignof(T) <= alignof(std::max_align_t), "realloc() does not guarantee this alignment");
   p = static_cast<T *>(c_realloc_bytes(const_cast<std::remove_cv_t<T> *>(p), n, sizeof(T)));
   return p;
}

/**
 * @brief Release C memory and set the pointer to `nullptr` - the replacement for `free()`
 *
 * Accepts a `nullptr` pointer and pointers to `const` and `void`. Only a named pointer (an lvalue of a
 * pointer type) compiles, because the pointer is set to `nullptr`: a temporary, an expression such as
 * `p + 1` or a non-pointer select the deleted overload below.
 *
 * @tparam T type of the memory block, may be `const` or `void`
 * @param p pointer to the memory block or `nullptr`; `nullptr` afterwards
 *
 * @note MT-NOTE: c_free() is MT safe
 */
template <typename T>
void
c_free(T *&p) noexcept {
   ::free(const_cast<void *>(static_cast<const void *>(p)));
   p = nullptr;
}

/**
 * @brief c_free() of anything but a named pointer does not compile
 *
 * Chosen for an rvalue (a temporary pointer, `p + 1`, `nullptr`) and for every argument that is not a
 * pointer; a named pointer selects the more specialised c_free(T *&).
 *
 * @tparam T type of the wrong argument
 * @param p the wrong argument
 */
template <typename T>
void
c_free(T &&p) = delete;

/**
 * @brief Deleter that releases memory with `free()`, for c_ptr
 */
struct free_deleter {
   /**
    * @brief Release a block from `malloc()`, `calloc()`, `realloc()` or `strdup()`
    *
    * Takes `const void *`, so that `c_ptr<const char>` can own a block that is only read.
    *
    * @param p pointer to the block or `nullptr`
    */
   void
   operator()(const void *p) const noexcept {
      ::free(const_cast<void *>(p));
   }
};

/**
 * @brief Owning pointer for memory that a C library call returns and that must be released with `free()`
 *
 * For `realpath(path, nullptr)`, `getline()`, `asprintf()`, `strdup()` results that cannot become a
 * `std::string` yet, and the like: the `free()` lives in the deleter, the owner releases it on every path
 * out of the scope. Also fits memory from c_alloc() and c_alloc_uninit(). It releases exactly one block, so
 * it does not fit results that own further blocks, such as the entry array of `scandir()`, whose entries
 * need a `free()` each. Never use it for memory from `new`; use `std::unique_ptr<T>` there.
 *
 * Example: `ocs::uti::c_ptr<char> real{realpath(path, nullptr)};`
 *
 * @tparam T type of the pointed-to memory, `T[]` for an array; may be `const`
 */
template <typename T>
using c_ptr = std::unique_ptr<T, free_deleter>;

} // namespace ocs::uti
