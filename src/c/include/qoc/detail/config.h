/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

/* What the compiler can do. The library works in C99, C11, C17 and C23 and in C++; newer standards only add checks, the
 * types and functions are always the same. */
#pragma once
#ifndef _QOC_C_CONFIG_H_
#define _QOC_C_CONFIG_H_

/* clang-format off */

/* C++ first, because a C++ compiler may define __STDC_VERSION__ too */
#ifdef __cplusplus
#define _QOC_STDC_VERSION 0L
#elif defined(__STDC_VERSION__)
#define _QOC_STDC_VERSION __STDC_VERSION__
#else
#define _QOC_STDC_VERSION 199901L /* MSVC without /std:c11 does not tell, but it knows what we need of C99 */
#endif

#if !defined(__cplusplus) && _QOC_STDC_VERSION < 199901L
#error "qoc requires C99 or newer"
#endif

/* GCC up to 14 and Clang up to 17 report 202000L for C23, so newer possibilities are also checked one by one */
#define _QOC_HAS_C11 (_QOC_STDC_VERSION >= 201112L)
#define _QOC_HAS_C23 (_QOC_STDC_VERSION > 201710L)

/* does the compiler know an attribute written as [[name]]? */
#if defined(__cplusplus) && defined(__has_cpp_attribute)
#if __cplusplus >= 201703L && __has_cpp_attribute(nodiscard)
#define _QOC_HAS_NODISCARD 1
#endif
#elif _QOC_HAS_C23 && defined(__has_c_attribute)
#if __has_c_attribute(nodiscard)
#define _QOC_HAS_NODISCARD 1
#endif
#endif

/* does the compiler know the type of an enum: enum name : type? C23 has it since GCC 13 and Clang 18 */
#ifdef __cplusplus
#define _QOC_HAS_ENUM_TYPE 1
#elif _QOC_HAS_C23 && defined(__clang__) && !defined(__apple_build_version__) && __clang_major__ >= 18
#define _QOC_HAS_ENUM_TYPE 1
#elif _QOC_HAS_C23 && defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 13
#define _QOC_HAS_ENUM_TYPE 1
#endif

/* clang-format on */

/**
 * @brief The compiler warns when the result of this function is not used: [[nodiscard]] in C23 and C++17, an attribute of GCC
 * and Clang in older standards, nothing in others.
 * @ingroup qoc_c
 */
#ifdef _QOC_HAS_NODISCARD
#define QOC_NODISCARD [[nodiscard]]
#elif defined(__GNUC__) || defined(__clang__)
#define QOC_NODISCARD __attribute__((warn_unused_result))
#else
#define QOC_NODISCARD
#endif

/* The type that holds an enum. Without it the size of every enum is checked by _QOC_STATIC_ASSERT. */
#ifdef _QOC_HAS_ENUM_TYPE
#define _QOC_ENUM_TYPE(type) : type
#else
#define _QOC_ENUM_TYPE(type)
#endif

/* A check during compilation. In C99 an array of a negative size stops it. */
#ifdef __cplusplus
#define _QOC_STATIC_ASSERT(condition, name) static_assert(condition, #name)
#elif _QOC_HAS_C11
#define _QOC_STATIC_ASSERT(condition, name) _Static_assert(condition, #name)
#else
#define _QOC_STATIC_ASSERT(condition, name) typedef char name[(condition) ? 1 : -1]
#endif

#endif /* _QOC_C_CONFIG_H_ */
