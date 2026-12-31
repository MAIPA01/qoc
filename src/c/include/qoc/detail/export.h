/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

#pragma once
#ifndef _QOC_C_EXPORT_H_
#define _QOC_C_EXPORT_H_

/**
 * @brief Marks functions that the library gives to others. CMake defines QOC_SHARED_LIBS for users of a shared library.
 * @ingroup qoc_c
 */
#if defined(_WIN32) && defined(QOC_EXPORTS)
#define QOC_API __declspec(dllexport)
#elif defined(_WIN32) && defined(QOC_SHARED_LIBS)
#define QOC_API __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#define QOC_API __attribute__((visibility("default")))
#else
#define QOC_API
#endif

#endif /* _QOC_C_EXPORT_H_ */
