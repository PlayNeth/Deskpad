/*
 *  UltraDefrag - powerful defragmentation tool for Windows NT.
 *  Copyright (c) 2007-2011 by Dmitri Arkhangelski (dmitriar@gmail.com).
 *  Copyright (c) 2011      by Jean-Pierre Andre for the Linux version
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/*
 *		identify the OS and compiler used
 *	and define integer, pointer and string types accordingly
 *
 *      Only these types can be used when interfacing with ntfs-3g
 */

#ifndef COMPILER_H
#define COMPILER_H 1









/*
 *		Specific configuration parameters
 *	Mostly to select a code variant
 */

/* truncate, instead of delete a region after a cluster move failed */
#define TRUNCREGION 1

#undef USE_MSVC

/*
 *            Compiler dependent keywords and types definitions
 */



#define LINUX 1
#define LINUXMODE 1
#define CURSES 1
#define STATIC_LIB 1   /* should not be here */

                                         /* 64 bits */
typedef long long LONGLONG;
typedef long long SLONGLONG;
typedef unsigned long long ULONGLONG;
typedef long long __int64;
typedef unsigned long long LELONGLONG;
                                         /* 32 bits */
typedef int LONG;
typedef unsigned int ULONG;
typedef int INT;
typedef unsigned int UINT;
typedef unsigned int LELONG;
                                         /* 16 bits */
typedef short SHORT;
typedef unsigned short USHORT;
typedef unsigned short LESHORT;
typedef unsigned short WCHAR; /* little endian ! */
#undef __WCHAR_TYPE__
#define __WCHAR_TYPE__ WCHAR

                                         /* 8 bits */
typedef signed char SCHAR;
typedef unsigned char UCHAR;

typedef long DWORD_PTR; /* integer with same size as a pointer */

typedef unsigned long SIZE_T;  /* size not important */

//typedef int BOOL;  // already in ntndk.h
typedef char BOOLEAN; /* has to be a char for data in ntfs.h */

typedef void VOID;

#define WINAPI
#define NTAPI
#define __stdcall
#define __cdecl
#define signed






/*
 *            Types definitions relying on types defined above
 */


#define FALSE 0
#define TRUE (!FALSE)

typedef union {
	LONGLONG QuadPart;
} LARGE_INTEGER;

typedef ULONGLONG USN;

typedef UINT DWORD;

typedef USHORT WORD;

typedef WCHAR utf16_t;

typedef SCHAR CHAR;
typedef SCHAR CCHAR; /* to be clarified (not const !) */
typedef UCHAR BYTE;

typedef ULONG *PULONG;
typedef DWORD *PDWORD;
typedef DWORD *LPDWORD;

typedef WCHAR *PWSTR;
typedef WCHAR *LPWSTR;
typedef const WCHAR *LPCWSTR;
typedef const WCHAR *PCWSTR;

typedef SCHAR *LPTSTR;
typedef SCHAR *LPSTR;
typedef SCHAR *PCHAR;
typedef UCHAR *PUCHAR;
typedef const SCHAR *LPCTSTR;

typedef LARGE_INTEGER *PLARGE_INTEGER;

typedef VOID *HANDLE;
typedef VOID *HMODULE;
typedef HANDLE *PHANDLE;

typedef VOID *PVOID;
typedef VOID *LPVOID;
typedef const VOID *LPCVOID;

PCWSTR UTF16(const char*); /* must return permanent storage */

/*
 *           Misc keywords
 */

#define IN
#define OUT
#define INOUT

#define ANYSIZE_ARRAY 1



/*
 *                       String definitions
 */


typedef char utf_t;     /* usual strings are utf-8 encoded */
#define utflen(s) strlen(s)
#define utfcpy(d,s) strcpy(d,s)
#define utfcmp(d,s) strcmp(d,s)
#define utfcat(d,s) strcat(d,s)
#define utfncpy(d,s,n) strncpy(d,s,n)
#define utfchr(s,c) strchr(s,c)
#define utfrchr(s,c) strrchr(s,c)
#define utfstr(s,t) strstr(s,t)
#define winx_utfdup(s) winx_strdup(s)
#define utftol(s) atol(s)
#define utftoi(s) atoi(s)

int utf16len(const utf16_t*);
utf16_t *utf16ncpy(utf16_t*, const utf16_t*, int size);
utf16_t *utf16cpy(utf16_t*, const utf16_t*);
int utf16cmp(const utf16_t*, const utf16_t*);

int utfmixcmp(const utf16_t*, const utf_t*);

#define UTF(s) s  /* no () ! */
#define UTFSTR "s"
#define LSTR "s"
#define WSTR "s"
#define LL64 "ll"



#ifndef _MYENDIANS_H   /* endians checking mode (C++) */

#define GET_LESHORT(x) ((USHORT)(x))
#define GET_LELONG(x) ((ULONG)(x))
#define GET_LELONGLONG(x) ((ULONGLONG)(x))
#define SET_LESHORT(x) ((LESHORT)(x))
#define SET_LELONG(x) ((LELONG)(x))
#define SET_LELONGLONG(x) ((LELONGLONG)(x))

#endif /* _MYENDIANS_H  */


struct _IO_FILE;
int safe_fprintf(struct _IO_FILE*, const char*, ...);
void safe_dump(struct _IO_FILE*, const char*, const char*, int);
const char *calledfrom(void*);

#endif /* COMPILER_H */
