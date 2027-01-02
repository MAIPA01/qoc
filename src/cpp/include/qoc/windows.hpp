/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// The few functions of Windows that qoc calls, declared here instead of including <windows.h>: that header brings
// thousands of names and macros (near, far, small, min...) into every program that uses qoc. The declarations are the same
// as in <windows.h>, so including both is fine.

#pragma once
#ifndef _QOC_WINDOWS_HPP_
#define _QOC_WINDOWS_HPP_

#ifdef _WIN32

// NOLINTBEGIN
struct _SECURITY_ATTRIBUTES;
struct _OVERLAPPED;
struct _FILETIME;

extern "C" {
	__declspec(dllimport) void* __stdcall CreateFileW(const wchar_t* name, unsigned long access, unsigned long share,
	  ::_SECURITY_ATTRIBUTES* security, unsigned long creation, unsigned long flags, void* pattern);
	__declspec(dllimport) int __stdcall WriteFile(void* file, const void* data, unsigned long size, unsigned long* written,
	  ::_OVERLAPPED* overlapped);
	__declspec(dllimport) int __stdcall SetFileTime(void* file, const ::_FILETIME* created, const ::_FILETIME* read,
	  const ::_FILETIME* written);
	__declspec(dllimport) int __stdcall CloseHandle(void* file);
	__declspec(dllimport) unsigned long __stdcall GetLastError(void);
}
// NOLINTEND

#endif // _WIN32

#endif // _QOC_WINDOWS_HPP_
