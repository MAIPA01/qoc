/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

#pragma once
#ifndef _QOC_C_VERSION_H_
#define _QOC_C_VERSION_H_

/**
 * @defgroup qoc_c_version version
 * @ingroup qoc_c
 * @brief Version of the library (<qoc/detail/version.h>).
 * @{
 */

/* <qoc/config.hpp> of the library for C++ has the same macros */
#ifndef QOC_VERSION_MAJOR
/** @brief Version of the library, major part. */
#define QOC_VERSION_MAJOR 2
/** @brief Version of the library, minor part. */
#define QOC_VERSION_MINOR 0
/** @brief Version of the library, patch part. */
#define QOC_VERSION_PATCH 0

#define _QOC_STRINGIFY_HELPER(x) #x

#define _QOC_VERSION_TO_STRING(major, minor, patch)                                                \
	_QOC_STRINGIFY_HELPER(major) "." _QOC_STRINGIFY_HELPER(minor) "." _QOC_STRINGIFY_HELPER(patch)
#define _QOC_VERSION_TO_INT(major, minor, patch) (((major) * 10000) + ((minor) * 100) + (patch))

/** @brief Version as "major.minor.patch". */
#define QOC_VERSION_STRING _QOC_VERSION_TO_STRING(QOC_VERSION_MAJOR, QOC_VERSION_MINOR, QOC_VERSION_PATCH)
/** @brief Version as major * 10000 + minor * 100 + patch. */
#define QOC_VERSION_INT _QOC_VERSION_TO_INT(QOC_VERSION_MAJOR, QOC_VERSION_MINOR, QOC_VERSION_PATCH)
/** @brief Same as QOC_VERSION_STRING. */
#define QOC_VERSION QOC_VERSION_STRING
#endif

/** @} */

#endif /* _QOC_C_VERSION_H_ */
