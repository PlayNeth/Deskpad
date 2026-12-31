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
 * @file misc.c
 * @brief Miscellaneous system functions.
 * @addtogroup Miscellaneous
 * @{
 */

#include "zenwinx.h"

/**
 * @brief Returns the version of Windows.
 * @return major_version_number * 10 + minor_version_number.
 * @note
 * - Works fine on NT 4.0 and later systems. Otherwise always returns 40.
 * - Useless on Windows 9x. Though, the complete zenwinx library is useless
 * there since there are many required calls missing in ntdll library 
 * on windows 9x.
 * @par Example:
 * @code 
 * if(winx_get_os_version() >= WINDOWS_XP){
 *     // we are running on XP or later system
 * }
 * @endcode
 */
int winx_get_os_version(void)
{
    return WINDOWS_VISTA; /* the volume is dealt with as it would there */
}

/**
 * @brief Sets a system error mode.
 * @param[in] mode the process error mode.
 * @return Zero for success, negative value otherwise.
 * @note 
 * - Mode constants aren't the same as in Win32 SetErrorMode() call.
 * - Use INTERNAL_SEM_FAILCRITICALERRORS constant to 
 *   disable the critical-error-handler message box. After that
 *   you can for example try to read a missing floppy disk without 
 *   any popup windows displaying error messages.
 * - winx_set_system_error_mode(1) call is equal to SetErrorMode(0).
 * - Other mode constants can be found in ReactOS sources, but
 *   they need to be tested carefully because they were never
 *   officially documented.
 * @par Example:
 * @code
 * winx_set_system_error_mode(INTERNAL_SEM_FAILCRITICALERRORS);
 * @endcode
 */
int winx_set_system_error_mode(unsigned int mode)
{
    NTSTATUS Status;

    Status = NtSetInformationProcess(NtCurrentProcess(),
                    ProcessDefaultHardErrorMode,
                    (PVOID)&mode,
                    sizeof(int));
    if(!NT_SUCCESS(Status)){
        DebugPrintEx(Status,"winx_set_system_error_mode: "
                "cannot set system error mode %u",mode);
        return (-1);
    }
    return 0;
}

/** @} */
