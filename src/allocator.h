/** `allocator_t` - Interface for custom allocators in C.

    `allocator_t` is an interface for using and creating custom allocators
    that enables you to swap in arenas, pools and debug allocators into
    existing C libraries, thus helping you write safer and faster code.

    With `allocator_t` you can break the global allocator paradigm
    present in C and use the right tool for each situation.

    You can use `allocator_t` with existing C libraries through
    wrapper headers that are provided alongside this one.

    SPDX-FileCopyrightText: 2025-2026 Предраг Јовановић
    SPDX-License-Identifier: Apache-2.0

    Copyright 2025-2026 Предраг Јовановић

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
**/

#ifndef ALLOCATOR_T
#define ALLOCATOR_T

#include <stddef.h>

#ifndef ALLOCATOR_API
    #define ALLOCATOR_API static inline
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define ALLOCATOR_T_VERSION_MAJOR 1
#define ALLOCATOR_T_VERSION_MINOR 3
#define ALLOCATOR_T_VERSION_PATCH 0
/* 10300 for 1.3.0 */
#define ALLOCATOR_T_VERSION                                              \
    (ALLOCATOR_T_VERSION_MAJOR * 10000 + ALLOCATOR_T_VERSION_MINOR * 100 \
     + ALLOCATOR_T_VERSION_PATCH)

/* Alignment of a type, in every C and C++ version. */
#ifndef ALLOCATOR_ALIGNOF
    #if defined(__cplusplus) && __cplusplus >= 201103L
        #define ALLOCATOR_ALIGNOF(type) alignof(type)
    #elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
        #define ALLOCATOR_ALIGNOF(type) _Alignof(type)
    #elif defined(__GNUC__) || defined(__clang__)
        #define ALLOCATOR_ALIGNOF(type) __alignof__(type)
    #elif defined(_MSC_VER)
        #define ALLOCATOR_ALIGNOF(type) __alignof(type)
    #else
        #define ALLOCATOR_ALIGNOF(type) \
            offsetof(                   \
                struct {                \
                    char c;             \
                    type member;        \
                },                      \
                member                  \
            )
    #endif
#endif

/* The alignment `malloc` guarantees: `alignof(max_align_t)` since C11 and
   C++11. Before them, a copy of the compiler's own `max_align_t` (GCC and
   Clang), or the most demanding basic type. */
#ifndef ALLOCATOR_MAX_ALIGN
    #if (defined(__cplusplus) && __cplusplus >= 201103L)              \
        || (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L)
        #define ALLOCATOR_MAX_ALIGN ((size_t)ALLOCATOR_ALIGNOF(max_align_t))
    #elif (defined(__GNUC__) || defined(__clang__)) && !defined(__APPLE__)
typedef struct allocator_max_align_t {
    __extension__ long long ll
        __attribute__((__aligned__(__alignof__(long long))));
    long double ld __attribute__((__aligned__(__alignof__(long double))));
        #if defined(__i386__) && !defined(__clang__)
    __extension__ __float128 f128
        __attribute__((__aligned__(__alignof__(__float128))));
        #endif
} allocator_max_align_t;

        #define ALLOCATOR_MAX_ALIGN                            \
            ((size_t)ALLOCATOR_ALIGNOF(allocator_max_align_t))
    #else
typedef union allocator_max_align_t {
    long double ld;
    double d;
    long l;
    void *p;
    void (*fp)(void);
} allocator_max_align_t;

        #define ALLOCATOR_MAX_ALIGN                            \
            ((size_t)ALLOCATOR_ALIGNOF(allocator_max_align_t))
    #endif
#endif

typedef struct allocator_t allocator_t;

typedef void *(allocator_fn)(allocator_t * self,
                             void *ptr,
                             size_t old,
                             size_t size,
                             size_t zalign);

struct allocator_t {
    allocator_fn *const interface;
};

/* `allocator_failure` and `allocator_default` are read where `allocator.h` is
   first included, so define them before including any allocator header. */
#ifndef allocator_failure
    #include <stdlib.h>
    #define allocator_failure(m_alloc, m_ptr, m_old, m_size, m_zalign) abort()
#endif
#ifndef allocator_default
    #define allocator_default(m_ptr, m_old, m_size, m_zalign) NULL
#endif

ALLOCATOR_API void *allocator_call(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t zalign
) {
    if (!alloc || !alloc->interface) {
        return allocator_default(ptr, old, size, zalign);
    }
    return alloc->interface(alloc, ptr, old, size, zalign);
}

ALLOCATOR_API void *allocator_callx(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t zalign
) {
    void *res = allocator_call(alloc, ptr, old, size, zalign);
    if (res == NULL) {
        allocator_failure(alloc, ptr, old, size, zalign);
    }
    return res;
}

ALLOCATOR_API void *allocate(allocator_t *alloc, size_t size) {
    return allocator_call(alloc, NULL, 0, size, 0);
}

ALLOCATOR_API void *allocate_aligned(
    allocator_t *alloc, size_t size, size_t align
) {
    return allocator_call(alloc, NULL, 0, size, align & ~1);
}

ALLOCATOR_API void *reallocate(
    allocator_t *alloc, void *ptr, size_t old, size_t size
) {
    return allocator_call(alloc, ptr, old, size, 0);
}

ALLOCATOR_API void *reallocate_aligned(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t align
) {
    return allocator_call(alloc, ptr, old, size, align & ~1);
}

ALLOCATOR_API void *zallocate(allocator_t *alloc, size_t size) {
    return allocator_call(alloc, NULL, 0, size, 1);
}

ALLOCATOR_API void *zallocate_aligned(
    allocator_t *alloc, size_t size, size_t align
) {
    return allocator_call(alloc, NULL, 0, size, align | 1);
}

ALLOCATOR_API void *zreallocate(
    allocator_t *alloc, void *ptr, size_t old, size_t size
) {
    return allocator_call(alloc, ptr, old, size, 1);
}

ALLOCATOR_API void *zreallocate_aligned(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t align
) {
    return allocator_call(alloc, ptr, old, size, align | 1);
}

ALLOCATOR_API void deallocate(allocator_t *alloc, void *ptr, size_t old) {
    allocator_call(alloc, ptr, old, 0, 0);
}

ALLOCATOR_API void *xallocate(allocator_t *alloc, size_t size) {
    return allocator_callx(alloc, NULL, 0, size, 0);
}

ALLOCATOR_API void *xallocate_aligned(
    allocator_t *alloc, size_t size, size_t align
) {
    return allocator_callx(alloc, NULL, 0, size, align & ~1);
}

ALLOCATOR_API void *xreallocate(
    allocator_t *alloc, void *ptr, size_t old, size_t size
) {
    return allocator_callx(alloc, ptr, old, size, 0);
}

ALLOCATOR_API void *xreallocate_aligned(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t align
) {
    return allocator_callx(alloc, ptr, old, size, align & ~1);
}

ALLOCATOR_API void *xzallocate(allocator_t *alloc, size_t size) {
    return allocator_callx(alloc, NULL, 0, size, 1);
}

ALLOCATOR_API void *xzallocate_aligned(
    allocator_t *alloc, size_t size, size_t align
) {
    return allocator_callx(alloc, NULL, 0, size, align | 1);
}

ALLOCATOR_API void *xzreallocate(
    allocator_t *alloc, void *ptr, size_t old, size_t size
) {
    return allocator_callx(alloc, ptr, old, size, 1);
}

ALLOCATOR_API void *xzreallocate_aligned(
    allocator_t *alloc, void *ptr, size_t old, size_t size, size_t align
) {
    return allocator_callx(alloc, ptr, old, size, align | 1);
}

ALLOCATOR_API void deallocate_all(allocator_t *alloc) {
    allocator_call(alloc, (void *)alloc, 0, 0, 0);
}

#ifdef __cplusplus
}
#endif

#endif