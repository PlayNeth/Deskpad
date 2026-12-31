/*
 *  ZenWINX - WIndows Native eXtended library.
 *  Copyright (c) 2009-2011 by Dmitri Arkhangelski (dmitriar@gmail.com).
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
 * @file time.c
 * @brief Time and performance.
 * @addtogroup Time
 * @{
 */

#include "zenwinx.h"
#include <sys/time.h>

/**
 * @brief Converts a time value in seconds to the formatted string.
 * @param[in] time the time interval, in seconds.
 * @param[out] buffer the storage for the resulting string.
 * @param[in] size the length of the buffer, in characters.
 * @return The number of characters stored.
 * @note The time interval should not exceed 140 years
 * (0xFFFFFFFF seconds), otherwise it will be truncated.
 */
int winx_time2str(ULONGLONG time,char *buffer,int size)
{
    unsigned int y,d,h,m,s;
    ULONG t;
    int result;
    
    if(buffer == NULL || size <= 0)
        return 0;

    t = (ULONG)time; /* because w2k has no _aulldvrm() call in ntdll.dll */
    y = t / (3600L * 24 * 365);
    t = t % (3600L * 24 * 365);
    d = t / (3600L * 24);
    t = t % (3600L * 24);
    h = t / 3600;
    t = t % 3600;
    m = t / 60;
    s = t % 60;
    
    result = _snprintf(buffer,size - 1,
        "%uy %ud %uh %um %us",
        y,d,h,m,s);
    buffer[size - 1] = 0;
    return result;
}

/**
 * @internal
 * @brief Internal variable used
 * to log winx_xtime failure once.
 */
int xtime_failed = 0;

/**
 * @brief Returns time interval since 
 * some abstract unique event in the past.
 * @return Time, in milliseconds.
 * Zero indicates failure.
 * @note
 * - Useful for performance measures.
 * - Has no physical meaning.
 */
ULONGLONG winx_xtime(void)
{
    struct timeval tv;
    struct timezone tz;

    if (gettimeofday(&tv,&tz))
        tv.tv_sec = tv.tv_usec = 0;
    return (1000*(ULONGLONG)tv.tv_sec + (tv.tv_usec/1000000));
}

/**
 * @brief Retrieves the current local time
 * in a human understandable format.
 * @param[out] t pointer to structure
 * receiving the current local time.
 * @return Zero for success, negative value otherwise.
 */
int winx_get_local_time(winx_time *t)
{
    LARGE_INTEGER SystemTime;
    LARGE_INTEGER LocalTime;
    TIME_FIELDS TimeFields;
    NTSTATUS Status;
    
    if(t == NULL)
        return (-1);
    
    Status = NtQuerySystemTime(&SystemTime);
    if(Status != STATUS_SUCCESS){
        DebugPrintEx(Status,"winx_get_local_time: NtQuerySystemTime failed");
        return (-1);
    }
    
    Status = RtlSystemTimeToLocalTime(&SystemTime,&LocalTime);
    if(Status != STATUS_SUCCESS){
        DebugPrintEx(Status,"winx_get_local_time: RtlSystemTimeToLocalTime failed");
        return (-1);
    }
    
    RtlTimeToTimeFields(&LocalTime,&TimeFields);
    t->year = TimeFields.Year;
    t->month = TimeFields.Month;
    t->day = TimeFields.Day;
    t->hour = TimeFields.Hour;
    t->minute = TimeFields.Minute;
    t->second = TimeFields.Second;
    t->milliseconds = TimeFields.Milliseconds;
    t->weekday = TimeFields.Weekday;
    return 0;
}

/** @} */
