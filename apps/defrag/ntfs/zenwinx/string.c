/*
 *  ZenWINX - WIndows Native eXtended library.
 *  Copyright (c) 2007-2011 by Dmitri Arkhangelski (dmitriar@gmail.com).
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

/**
 * @file string.c
 * @brief Strings.
 * @addtogroup String
 * @{
 */

#include "zenwinx.h"
#include <math.h> /* for pow function */

/**
 * @brief Size of the buffer used by winx_vsprintf
 * initially. Larger sizes tend to reduce time needed
 * to format long strings.
 */
#define WINX_VSPRINTF_BUFFER_SIZE 128

/**
 * @brief Reliable _toupper analog.
 * @details MSDN states: "In order for toupper to give
 * the expected results, __isascii and islower must both
 * return nonzero". winx_toupper has no such limitation.
 * @note Converts ANSI characters, does not accept other
 * encodings.
 */
char winx_toupper(char c)
{
    char s[2];
    
    s[0] = c;
    s[1] = 0;
    (void)_strupr(s);

    return s[0];
}

/**
 * @brief Reliable _tolower analog.
 * @details MSDN states: "In order for tolower to give
 * the expected results, __isascii and isupper must both
 * return nonzero". winx_tolower has no such limitation.
 * @note Converts ANSI characters, does not accept other
 * encodings.
 */
char winx_tolower(char c)
{
    char s[2];
    
    s[0] = c;
    s[1] = 0;
    (void)_strlwr(s);

    return s[0];
}

/**
 * @brief strdup equivalent.
 */
char *winx_strdup(const char *s)
{
    int length;
    char *cp;
    
    if(s == NULL)
        return NULL;
    
    length = strlen(s);
    cp = winx_heap_alloc((length + 1) * sizeof(char));
    if(cp) strcpy(cp,s);
    return cp;
}


/*    1. utfstr(UTF("AGTENTLEPSE.SDFGSDFSDFSRG"),UTF("AGTENTLEPSE")); x 1 mln. times = 63 ms
    2. empty cycle = 0 ms
    3. utfistr(UTF("AGTENTLEPSE.SDFGSDFSDFSRG"),UTF("AGTENTLEPSE")); x 1 mln. times = 340 ms
    4. utfistr 2 kanji strings x 1 mln. times = 310 ms
    WCHAR s1[] = {0x30ea,0x30e0,0x30fc,0x30d0,0x30d6,0x30eb,0x30e1,0x30c7,0x30a3,0x30a2,0x306f,0x9664,0x5916,0};
    WCHAR s2[] = {0x30ea,0x30e0,0x30fc,0x30d0,0x30d6,0x30eb,0x30e1,0x30c7,0x30a3,0x30a2,0x306f,0};
    ULONGLONG t = _rdtsc();
    for(i = 0; i < 1000000; i++) utfistr(s1,s2);//utfistr(UTF("AGTENTLEPSE.SDFGSDFSDFSRG"),UTF("AGTENTLEPSE"));
    DbgPrint("AAAA %" LL64 "u ms\n",(ULONGLONG)(_rdtsc() - t));
*/

/**
 * @brief Case insensitive version of utfstr.
 */
utf_t *winx_utfistr(const utf_t * wcs1,const utf_t * wcs2)
{
    const utf_t *cp = (utf_t *)wcs1;
    const utf_t *s1, *s2;

    if(wcs1 == NULL || wcs2 == NULL) return NULL;
    
    while(*cp){
        s1 = cp;
        s2 = (utf_t *)wcs2;
        
        while(*s1 && *s2 && !( utflower(*s1) - utflower(*s2) )){ s1++, s2++; }
        if(!*s2) return (utf_t *)cp;
        cp++;
    }
    
    return NULL;
}

/**
 * @brief Robust and flexible alternative to _vsnprintf.
 * @param[in] format the format specification.
 * @param[in] arg pointer to list of arguments.
 * @return Pointer to the formatted string, NULL
 * indicates failure. The string must be deallocated
 * by winx_heap_free after its use.
 * @note Optimized for speed, can allocate more memory than needed.
 */
char *winx_vsprintf(const char *format,va_list arg)
{
    char *buffer;
    int size;
    int result;
    
    /*
    * Avoid winx_dbg_xxx calls here
    * to avoid recursion.
    */
    
    if(format == NULL)
        return NULL;
    
    /* set an initial buffer size */
    size = WINX_VSPRINTF_BUFFER_SIZE;
    do {
        buffer = winx_heap_alloc(size);
        if(buffer == NULL)
            return NULL;
        memset(buffer,0,size); /* needed for _vsnprintf */
        result = _vsnprintf(buffer,size,format,arg);
        if(result != -1 && result != size)
            return buffer;
        /* buffer is too small; try to allocate two times larger */
        winx_heap_free(buffer);
        size <<= 1;
        if(size <= 0)
            return NULL;
    } while(1);
    
    return NULL;
}

/**
 * @brief Robust and flexible alternative to _snprintf.
 * @param[in] format the format specification.
 * @param[in] ... the arguments.
 * @return Pointer to the formatted string, NULL
 * indicates failure. The string must be deallocated
 * by winx_heap_free after its use.
 * @note Optimized for speed, can allocate more memory than needed.
 */
char *winx_sprintf(const char *format, ...)
{
    va_list arg;
    
    if(format){
        va_start(arg,format);
        return winx_vsprintf(format,arg);
    }
    
    return NULL;
}

/*
* Lightweight alternative for regular expressions.
*/

/**
 * @brief Searches for patterns in a string.
 * @param[in] string the string to search in.
 * @param[in] patterns the list of patterns
 * to be searched for.
 * @return Nonzero value indicates
 * that at least one pattern has been found.
 */
int winx_patfind(const utf_t *string,winx_patlist *patterns)
{
    int i;
    utf_t *result;
    
    if(patterns == NULL || string == NULL)
        return 0;
    
    for(i = 0; i < patterns->count; i++){
        if(patterns->flags & WINX_PAT_ICASE)
            result = winx_utfistr(string,patterns->array[i]);
        else
            result = utfstr(string,patterns->array[i]);
        if(result)
            return 1; /* pattern found */
    }
    /* no patterns found */
    return 0;
}

/**
 * @brief Frees resources allocated by winx_patcomp.
 * @param[in] patterns the list of patterns.
 */
void winx_patfree(winx_patlist *patterns)
{
    if(patterns == NULL)
        return;
    
    /* free allocated memory */
    if(patterns->string)
        winx_heap_free(patterns->string);
    if(patterns->array)
        winx_heap_free(patterns->array);
    
    /* reset all fields of the structure */
    patterns->flags = 0;
    patterns->count = 0;
    patterns->array = NULL;
    patterns->string = NULL;
}

/*
* End of lightweight alternative for regular expressions.
*/

/**
 * @brief Converts number of bytes
 * to a human readable string.
 * @param[in] bytes number of bytes.
 * @param[in] digits number of digits after a dot.
 * @param[out] buffer pointer to string receiving
 * converted number of bytes.
 * @param[in] length the length of the buffer, in characters.
 * @return A number of characters stored, not counting the 
 * terminating null character. If the number of characters
 * required to store the data exceeds length, then length 
 * characters are stored in buffer and a negative value is returned.
 * @todo Investigate how many digits can be successfully calculated.
 */
int winx_bytes_to_hr(ULONGLONG bytes, int digits, char *buffer, int length)
{
    char *suffixes[] = { "b", "Kb", "Mb", "Gb", "Tb", "Pb", "Eb", "Zb", "Yb" };
    ULONGLONG n; /* an integer part of the result */
    ULONGLONG m; /* a multiplier */
    ULONGLONG r; /* a rest */
    int i;       /* an index for the suffixes array */
    double rd;
    char spec[] = "%" LL64 "u.%000" LL64 "u %s";
    int result;
    
    DbgCheck3(digits >= 0, buffer != NULL, length > 0, "winx_bytes_to_hr", -1);

    for(n = bytes, m = 1, i = 0; n >> 10; n >>= 10, m <<= 10, i++){}
    r = bytes - n * m;
    
    /* Win DDK cannot convert ULONGLONG to double directly, */
    /* but now it's safe to convert both r and m through LONGLONG */
    rd = (double)(LONGLONG)r / (double)(LONGLONG)m;
    rd *= pow(10, digits);
    /* convertion to LONGLONG is needed for MinGW */
    /* it is safe, but may lower a highest possible precision */
    r = (ULONGLONG)(LONGLONG)rd;
    
    if(digits == 0){
        result = _snprintf(buffer, length - 1, "%" LL64 "u %s", (ULONGLONG)n, suffixes[i]);
    } else {
        spec[4 + sizeof(LL64)] = '0' + digits / 10;
        spec[5 + sizeof(LL64)] = '0' + digits % 10;
        result = _snprintf(buffer, length - 1, spec, (ULONGLONG)n, (ULONGLONG)r, suffixes[i]);
    }
    return result;
}

/** @} */
