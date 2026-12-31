/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

#pragma once
#ifndef _QOC_CONFIG_HPP_
#define _QOC_CONFIG_HPP_

/**
 * @defgroup qoc_config config
 * @ingroup qoc
 * @brief Version of the library and detection of what the compiler can do (<qoc/config.hpp>).
 * @{
 */
#pragma region VERSION
// <qoc/qoc.h> of the library for C has the same macros
#ifndef QOC_VERSION_MAJOR
/// @brief Version of the library (major, minor, patch). The format of the files has a version of its own, see
/// qoc::format_version.
/// @{
#define QOC_VERSION_MAJOR 2
#define QOC_VERSION_MINOR 0
#define QOC_VERSION_PATCH 0
/// @}

#define _QOC_STRINGIFY_HELPER(x) #x

#define _QOC_VERSION_TO_STRING(major, minor, patch)                                                \
	_QOC_STRINGIFY_HELPER(major) "." _QOC_STRINGIFY_HELPER(minor) "." _QOC_STRINGIFY_HELPER(patch)
#define _QOC_VERSION_TO_INT(major, minor, patch) (((major) * 10'000) + ((minor) * 100) + (patch))

/// @brief Version as "major.minor.patch".
#define QOC_VERSION_STRING _QOC_VERSION_TO_STRING(QOC_VERSION_MAJOR, QOC_VERSION_MINOR, QOC_VERSION_PATCH)
/// @brief Version as major * 10000 + minor * 100 + patch.
#define QOC_VERSION_INT _QOC_VERSION_TO_INT(QOC_VERSION_MAJOR, QOC_VERSION_MINOR, QOC_VERSION_PATCH)
/// @brief Same as QOC_VERSION_STRING.
#define QOC_VERSION QOC_VERSION_STRING
#endif
#pragma endregion

#pragma region LAST_UPDATE
/// @brief Date of the last update (day, month, year).
/// @{
#define QOC_LAST_UPDATE_DAY	  31
#define QOC_LAST_UPDATE_MONTH 12
#define QOC_LAST_UPDATE_YEAR  2026
/// @}

#define _QOC_LAST_UPDATE_DATE_HELPER(day, month, year)                                          \
	_QOC_STRINGIFY_HELPER(day) "." _QOC_STRINGIFY_HELPER(month) "." _QOC_STRINGIFY_HELPER(year)

/// @brief Date of the last update as "day.month.year".
#define QOC_LAST_UPDATE_DATE _QOC_LAST_UPDATE_DATE_HELPER(QOC_LAST_UPDATE_DAY, QOC_LAST_UPDATE_MONTH, QOC_LAST_UPDATE_YEAR)
#pragma endregion

#pragma region VERSION_CHECKS
// clang-format off
// MSVC reports 199711L in __cplusplus unless /Zc:__cplusplus is used, _MSVC_LANG is always correct
#if defined(_MSVC_LANG) && _MSVC_LANG > __cplusplus
#define _QOC_CPLUSPLUS _MSVC_LANG
#else
#define _QOC_CPLUSPLUS __cplusplus
#endif

#if _QOC_CPLUSPLUS < 202002L
#error "qoc requires C++20 or newer"
#endif

#include <version>

#define _QOC_HAS_CXX20 1

// GCC 13 reports 202100L and MSVC /std:c++latest 202004L for C++23
#if _QOC_CPLUSPLUS > 202002L
#define _QOC_HAS_CXX23 1
#else
#define _QOC_HAS_CXX23 0
#endif

// compilers implement C++26 gradually: every feature of it also needs its own check (__cpp_*)
#if _QOC_CPLUSPLUS > 202302L
#define _QOC_HAS_CXX26 1
#else
#define _QOC_HAS_CXX26 0
#endif

#if defined(__cpp_lib_byteswap) && __cpp_lib_byteswap >= 202110L
#define _QOC_HAS_BYTESWAP 1
#else
#define _QOC_HAS_BYTESWAP 0
#endif
// clang-format on
#pragma endregion

#pragma region EXCEPTIONS
// exceptions of the standard library (no memory, no threads) have to pass from one thread to another; with -fno-exceptions
// there are none
#if defined(__cpp_exceptions) && __cpp_exceptions
#define _QOC_TRY	   try
#define _QOC_CATCH_ALL catch (...)
#else
#define _QOC_TRY	   if constexpr (true)
#define _QOC_CATCH_ALL else
#endif
#pragma endregion

/// @}

#endif // _QOC_CONFIG_HPP_
