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
 * @file file.c
 * @brief File I/O.
 * @addtogroup File
 * @{
 */

#include "zenwinx.h"

/**
 * @brief fopen() native equivalent.
 * @note Only r, w, a, r+, w+, a+ modes are supported.
 */
WINX_FILE *winx_fopen(const char *filename,const char *mode)
{
    ANSI_STRING as;
    UNICODE_STRING us;
    NTSTATUS status;
    HANDLE hFile;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    ACCESS_MASK access_mask = FILE_GENERIC_READ;
    ULONG disposition = FILE_OPEN;
    WINX_FILE *f;

    DebugPrint("winx_fopen %s %s",filename,mode);
    DbgCheck2(filename,mode,"winx_fopen",NULL);

    RtlInitAnsiString(&as,filename);
    if(RtlAnsiStringToUnicodeString(&us,&as,TRUE) != STATUS_SUCCESS){
        DebugPrint("winx_fopen: cannot open %s: not enough memory",filename);
        return NULL;
    }
    InitializeObjectAttributes(&oa,&us,OBJ_CASE_INSENSITIVE,NULL,NULL);

    if(!strcmp(mode,"r")){
        access_mask = FILE_GENERIC_READ;
        disposition = FILE_OPEN;
    } else if(!strcmp(mode,"w")){
        access_mask = FILE_GENERIC_WRITE;
        disposition = FILE_OVERWRITE_IF;
    } else if(!strcmp(mode,"r+")){
        access_mask = FILE_GENERIC_READ | FILE_GENERIC_WRITE;
        disposition = FILE_OPEN;
    } else if(!strcmp(mode,"w+")){
        access_mask = FILE_GENERIC_READ | FILE_GENERIC_WRITE;
        disposition = FILE_OVERWRITE_IF;
    } else if(!strcmp(mode,"a")){
        access_mask = FILE_APPEND_DATA;
        disposition = FILE_OPEN_IF;
    } else if(!strcmp(mode,"a+")){
        access_mask = FILE_GENERIC_READ | FILE_APPEND_DATA;
        disposition = FILE_OPEN_IF;
    }
    access_mask |= SYNCHRONIZE;

    status = NtCreateFile(&hFile,
            access_mask,
            &oa,
            &iosb,
            NULL,
            FILE_ATTRIBUTE_NORMAL,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            disposition,
            FILE_SYNCHRONOUS_IO_NONALERT,
            NULL,
            0
            );
    RtlFreeUnicodeString(&us);
    if(status != STATUS_SUCCESS){
        DebugPrintEx(status,"winx_fopen: cannot open %s",filename);
        return NULL;
    }
    f = (WINX_FILE *)winx_heap_alloc(sizeof(WINX_FILE));
    if(!f){
        NtClose(hFile);
        DebugPrint("winx_fopen: cannot open %s: not enough memory",filename);
        return NULL;
    }
    f->hFile = hFile;
    f->roffset.QuadPart = 0;
    f->woffset.QuadPart = 0;
    f->io_buffer = NULL;
    f->io_buffer_size = 0;
    f->io_buffer_offset = 0;
    f->wboffset.QuadPart = 0;
    return f;
}

/**
 * @internal
 * @brief winx_fwrite helper.
 * @details Writes to the file directly
 * regardless of whether it is opened for
 * buffered i/o or not.
 */
static size_t winx_fwrite_helper(const void *buffer,size_t size,size_t count,WINX_FILE *f)
{
    NTSTATUS status;
    IO_STATUS_BLOCK iosb;
    
    DbgCheck2(buffer,f,"winx_fwrite_helper",0);

    status = NtWriteFile(f->hFile,NULL,NULL,NULL,&iosb,
             (void *)buffer,size * count,&f->woffset,NULL);
    if(NT_SUCCESS(status)){
        /*DebugPrint("waiting for %p at %" LL64 "u started",f,castu64(f->woffset.QuadPart));*/
        status = NtWaitForSingleObject(f->hFile,FALSE,NULL);
        /*DebugPrint("waiting for %p at %" LL64 "u completed",f,castu64(f->woffset.QuadPart));*/
        if(NT_SUCCESS(status)) status = iosb.Status;
    }
    if(status != STATUS_SUCCESS){
        DebugPrintEx(status,"winx_fwrite_helper: cannot write to a file");
        return 0;
    }
    if(iosb.Information == 0){ /* encountered on x64 XP */
        f->woffset.QuadPart += size * count;
        return count;
    }
    f->woffset.QuadPart += (size_t)iosb.Information;
    return ((size_t)iosb.Information / size);
}

/**
 * @brief Sends an I/O control code to the specified device.
 * @param[in] f the file handle.
 * @param[in] code the IOCTL code.
 * @param[in] description the string explaining
 * the meaning of the request, used by error handling code.
 * @param[in] in_buffer the input buffer pointer.
 * @param[in] in_size the input buffer size, in bytes.
 * @param[out] out_buffer the output buffer pointer.
 * @param[in] out_size the output buffer size, in bytes.
 * @param[out] pbytes_returned pointer to the variable receiving
 * the number of bytes written to the output buffer.
 * @return Zero for success, negative value otherwise.
 */
int winx_ioctl(WINX_FILE *f,
    int code,char *description,
    void *in_buffer,int in_size,
    void *out_buffer,int out_size,
    int *pbytes_returned)
{
    IO_STATUS_BLOCK iosb;
    NTSTATUS Status;

    DbgCheck1(f,"winx_ioctl",-1);
    
    /* required by x64 system, otherwise it may trash stack */
    if(out_buffer) RtlZeroMemory(out_buffer,out_size);
    
    if(pbytes_returned) *pbytes_returned = 0;
    if((code >> 16) == FILE_DEVICE_FILE_SYSTEM){
        Status = NtFsControlFile(f->hFile,NULL,NULL,NULL,
            &iosb,code,in_buffer,in_size,out_buffer,out_size);
    } else {
        Status = NtDeviceIoControlFile(f->hFile,NULL,NULL,NULL,
            &iosb,code,in_buffer,in_size,out_buffer,out_size);
    }
    if(NT_SUCCESS(Status)){
        Status = NtWaitForSingleObject(f->hFile,FALSE,NULL);
        if(NT_SUCCESS(Status)) Status = iosb.Status;
    }
    if(!NT_SUCCESS(Status)){
        if(description)
            DebugPrintEx(Status,"winx_ioctl: %s failed",description);
        else
            DebugPrintEx(Status,"winx_ioctl: IOCTL %u failed",code);
        return (-1);
    }
    if(pbytes_returned) *pbytes_returned = (int)iosb.Information;
    return 0;
}

/**
 * @brief fflush() native equivalent.
 * @return Zero for success, negative value otherwise.
 */
int winx_fflush(WINX_FILE *f)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK iosb;
    
    DbgCheck1(f,"winx_fflush",-1);

    Status = NtFlushBuffersFile(f->hFile,&iosb);
    if(!NT_SUCCESS(Status)){
        DebugPrintEx(Status,"winx_fflush: NtFlushBuffersFile failed");
        return (-1);
    }
    return 0;
}

/**
 * @brief fclose() native equivalent.
 */
void winx_fclose(WINX_FILE *f)
{
    if(f == NULL)
        return;
    
    if(f->io_buffer){
        /* write the rest of the data */
        if(f->io_buffer_offset)
            winx_fwrite_helper(f->io_buffer,1,f->io_buffer_offset,f);
        winx_heap_free(f->io_buffer);
    }

    if(f->hFile) NtClose(f->hFile);
    winx_heap_free(f);
}

/**
 * @internal
 */
struct names_pair {
    utf_t *original_name;
    utf_t *accepted_name;
};

/**
 * @internal
 * @brief Auxiliary table helping to replace
 * file name by name accepted by Windows
 * in case of special NTFS files.
 */
struct names_pair special_file_names[] = {
          /*
           * On Linux all characters except '/' and '\0' are allowed
           * in file names, so we use "//" to separate the file names
           * from the attribute names, and "/" to prefix the attribute
           * types. Unnamed attributes are prefixed by "///"
           */
    { UTF("$Secure//$SDH"),                 UTF("$Secure//$SDH/$INDEX_ALLOCATION") },
    { UTF("$Secure//$SII"),                 UTF("$Secure//$SII/$INDEX_ALLOCATION") },
    { UTF("$Extend/$Quota//$Q"),            UTF("$Extend/$Quota//$Q/$INDEX_ALLOCATION") },
    { UTF("$Extend/$Quota//$O"),            UTF("$Extend/$Quota//$O/$INDEX_ALLOCATION") },
    { UTF("$Extend/$ObjId//$O"),            UTF("$Extend/$ObjId//$O/$INDEX_ALLOCATION") },
    { UTF("$Extend/$Reparse//$R"),          UTF("$Extend/$Reparse//$R/$INDEX_ALLOCATION") },
    { NULL, NULL }
};

/**
 * @brief Opens the file for defragmentation related actions.
 * @param[in] f pointer to structure containing the file information.
 * @param[in] action one of the WINX_OPEN_XXX constants
 * indicating an action file needs to be opened for:
 * - WINX_OPEN_FOR_DUMP - open for FSCTL_GET_RETRIEVAL_POINTERS
 * - WINX_OPEN_FOR_BASIC_INFO - open for NtQueryInformationFile(FILE_BASIC_INFORMATION)
 * - WINX_OPEN_FOR_MOVE - open for FSCTL_MOVE_FILE
 * @param[out] phandle pointer to variable receiving file handle.
 * @return NTSTATUS code.
 */
NTSTATUS winx_defrag_fopen(winx_file_info *f,int action,HANDLE *phandle)
{
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;
    int win_version = winx_get_os_version();
    ACCESS_MASK access_rights = SYNCHRONIZE;
    ULONG flags = FILE_SYNCHRONOUS_IO_NONALERT;
    int length, i;
    char volume_letter;
    utf_t *path;
    utf_t buffer[MAX_PATH + 1];

    if(f == NULL || phandle == NULL)
        return STATUS_INVALID_PARAMETER;
    
    if(f->path == NULL)
        return STATUS_INVALID_PARAMETER;
    
    if(f->path[0] == 0)
        return STATUS_INVALID_PARAMETER;
    
    if(is_directory(f)){
        flags |= FILE_OPEN_FOR_BACKUP_INTENT;
    } else {
        flags |= FILE_NO_INTERMEDIATE_BUFFERING;
        
        if(win_version >= WINDOWS_VISTA)
            flags |= FILE_NON_DIRECTORY_FILE;
    }
    
    if(is_reparse_point(f)){
        /* open the point itself, not its target */
        flags |= FILE_OPEN_REPARSE_POINT;
    }

    /*
    * All files except of internal NTFS files
    * can be successfully opened with FILE_GENERIC_READ | SYNCHRONIZE
    * access rights on all of the supported versions of Windows.
    * To open internal NTFS files including $mft, we use more restricted rights.
    */
    if(win_version <= WINDOWS_2K){
        /* on Windows NT and Windows 2000 */
        if(is_encrypted(f)){
            /* encrypted files may require read access */
            access_rights |= FILE_GENERIC_READ;
        } else {
            /*
            * All other files can be successfully opened with a single
            * SYNCHRONIZE access. More advanced FILE_GENERIC_READ
            * rights may prevent opening of internal NTFS files on w2k.
            */
        }
    } else if(win_version == WINDOWS_XP || win_version == WINDOWS_2K3){
        /* On Windows XP and Windows Server 2003 */
        /*
        * All files can be opened with a single SYNCHRONIZE access.
        * More advanced FILE_GENERIC_READ rights prevent opening
        * of $mft file as well as other internal NTFS files.
        * http://forum.sysinternals.com/topic23950.html
        */
    } else if(win_version >= WINDOWS_VISTA){
        /* On Windows Vista and Windows 7 */
        /*
        * $Mft may require more advanced rights, 
        * than a single SYNCHRONIZE.
        */
        access_rights |= FILE_READ_ATTRIBUTES;
    }
    
    /* root folder needs FILE_READ_ATTRIBUTES to successfully retrieve FileBasicInformation,
    see http://msdn.microsoft.com/en-us/library/ff567052(VS.85).aspx */
    if(action == WINX_OPEN_FOR_BASIC_INFO)
        access_rights |= FILE_READ_ATTRIBUTES;
    
    /*
    * FILE_READ_ATTRIBUTES may also be needed 
    * for bitmaps on Windows XP as stated in:
    * http://www.microsoft.com/whdc/archive/2kuptoXP.mspx
    * However, nonresident bitmaps seem to be extraordinary.
    */
    
    /*
    * Handle special cases, according to
    * http://msdn.microsoft.com/en-us/library/windows/desktop/aa363911(v=vs.85).aspx
    */
    path = f->path;
    length = utflen(f->path);
    if(length >= 9){ /* to ensure that we have at least \??\X:\$x */
        if(f->path[7] == '$'){
            volume_letter = (char)f->path[4];
            for(i = 0; special_file_names[i].original_name; i++){
                if(winx_utfistr(f->path,special_file_names[i].original_name)){
                    if(utflen(f->path) == utflen(special_file_names[i].original_name) + 0x7){
                        _snwprintf(buffer,MAX_PATH,UTF("\\??\\%c:\\%" WSTR),volume_letter,
                            special_file_names[i].accepted_name);
                        buffer[MAX_PATH] = 0;
                        path = buffer;
                        DebugPrint("winx_defrag_fopen: %" WSTR " used instead of %" WSTR,printablepath(path,0),printablepath(f->path,0));
                        break;
                    }
                }
            }
        }
    }
    
    RtlInitUnicodeString(&us,path);
    InitializeObjectAttributes(&oa,&us,0,NULL,NULL);
    status = NtCreateFile(phandle,access_rights,&oa,&iosb,NULL,0,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                FILE_OPEN,flags,NULL,0);
    DebugPrint("winx_defrag_fopen: %" WSTR " status 0x%lx",printablepath(path,0),(long)status);
    /* (a name that can't be written in UTF-8 leads nowhere, or to another file) */
    if(status == STATUS_SUCCESS && ntfs_handle_inode(*phandle) != f->internal.BaseMftId){
        NtClose(*phandle);
        status = STATUS_UNSUCCESSFUL;
    }
    if(status != STATUS_SUCCESS)
        *phandle = NULL;
    return status;
}

/**
 * @brief Closes a file opened
 * by winx_defrag_fopen.
 */
void winx_defrag_fclose(HANDLE h)
{
    NtCloseSafe(h);
}

/** @} */
