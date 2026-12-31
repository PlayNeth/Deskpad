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
 * @file ftw.c
 * @brief File tree walk.
 * @addtogroup File
 * @{
 */

#include "zenwinx.h"

/**
 * @brief Size of the buffer dedicated
 * to list directory entries into.
 * @note Must be a multiple of sizeof(void *).
 */
#define FILE_LISTING_SIZE (16*1024)

/**
 * @brief Size of the buffer dedicated
 * to list file fragments into.
 * @details It is large enough to hold
 * GET_RETRIEVAL_DESCRIPTOR structure 
 * as well as 512 MAPPING_PAIR structures.
 */
#define FILE_MAP_SIZE (sizeof(GET_RETRIEVAL_DESCRIPTOR) - sizeof(MAPPING_PAIR) + 512 * sizeof(MAPPING_PAIR))

/**
 * @internal
 * @brief LCN of virtual clusters.
 */
#define LLINVALID ((ULONGLONG) -1)

/* external functions prototypes */
winx_file_info *ntfs_scan_disk(char volume_letter,
    int flags, ftw_filter_callback fcb, ftw_progress_callback pcb, 
    ftw_terminator t, void *user_defined_data);

/**
 * @internal
 * @brief Checks whether the file
 * tree walk must be terminated or not.
 * @return Nonzero value indicates that
 * termination is requested.
 */
static int ftw_check_for_termination(ftw_terminator t,void *user_defined_data)
{
    if(t == NULL)
        return 0;
    
    return t(user_defined_data);
}

/**
 * @internal
 * @brief Validates map of file blocks,
 * destroys it in case of errors found.
 */
void validate_blockmap(winx_file_info *f)
{
    winx_blockmap *b1 = NULL, *b2 = NULL;
    
#if 0
    /* seems to be too slow */
    for(b1 = f->disp.blockmap; b1; b1 = b1->next){
        if(b1->next == f->disp.blockmap) break;
        for(b2 = b1->next; b2; b2 = b2->next){
            /* does two blocks overlap? */
            //if(yes){
            //    destroy_blockmap();
            //    return;
            //}
            if(b2->next == f->disp.blockmap) break;
        }
    }
#else
    /* a simplified version */
    /* multiple blocks of zero VCN were detected on reparse points on 32-bit XP SP2 */
    b1 = f->disp.blockmap;
    if(b1) b2 = b1->next;
    if(b1 && b2 && b2 != b1){
        if(b1->vcn == b2->vcn){
            DebugPrint("validate_blockmap: %" WSTR ": wrong map detected:", printableutf(f->path));
            for(b1 = f->disp.blockmap; b1; b1 = b1->next){
                DebugPrint("VCN = %" LL64 "u, LCN = %" LL64 "u, LEN = %" LL64 "u",
                    b1->vcn, b1->lcn, b1->length);
                if(b1->next == f->disp.blockmap) break;
            }
            winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
            f->disp.clusters = 0;
            f->disp.fragments = 0;
            f->disp.flags = 0;
        }
    }
#endif
}

/**
 * @brief Retrieves information
 * about the file disposition.
 * @param[out] f pointer to
 * structure receiving the information.
 * @param[in] t address of procedure to be called
 * each time when winx_ftw_dump_file would like
 * to know whether it must be terminated or not.
 * Nonzero value, returned by terminator,
 * forces file dump to be terminated.
 * @param[in] user_defined_data pointer to data
 * passed to the registered terminator.
 * @return Zero for success,
 * negative value otherwise.
 * @note 
 * - Callback procedure should complete as quickly
 * as possible to avoid slowdown of the scan.
 * - For resident NTFS streams (small files and
 * directories located inside MFT) this function resets
 * all the file disposition structure fields to zero.
 */
int winx_ftw_dump_file(winx_file_info *f,
        ftw_terminator t, void *user_defined_data)
{
    GET_RETRIEVAL_DESCRIPTOR *filemap;
    HANDLE hFile;
    ULONGLONG startVcn;
    long counter; /* counts number of attempts to get information */
    #define MAX_COUNT 1000
    IO_STATUS_BLOCK iosb;
    NTSTATUS status;
    unsigned int i;
    winx_blockmap *block = NULL;
    
    DbgCheck1(f,"winx_ftw_dump_file",-1);
    
    /* reset disposition related fields */
    f->disp.clusters = 0;
    f->disp.fragments = 0;
    f->disp.flags = 0;
    winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
    
    DebugPrint("* Getting the runlist for file %" WSTR " %" LL64 "d descriptor at 0x%lx",printablepath(f->path,0),(long long)f->internal.BaseMftId,(long)f);
    /* open the file */
    status = winx_defrag_fopen(f,WINX_OPEN_FOR_DUMP,&hFile);
    if(status != STATUS_SUCCESS){
        DebugPrintEx(status,"winx_ftw_dump_file: cannot open %" WSTR,printablepath(f->path,0));
        return 0; /* file is locked by system */
    }
    
    /* allocate memory */
    filemap = winx_heap_alloc(FILE_MAP_SIZE);
    if(filemap == NULL){
        DebugPrint("winx_ftw_dump_file: cannot allocate %u bytes of memory",
            FILE_MAP_SIZE);
        winx_defrag_fclose(hFile);
        return (-1);
    }
    
    /* dump the file */
    startVcn = 0;
    counter = 0;
    do {
        memset(filemap,0,FILE_MAP_SIZE);

        DebugPrint("NtDeviceIoControlFile ftw.c code 0x%lx position 0x%" LL64 "x",(long)FSCTL_GET_RETRIEVAL_POINTERS,startVcn);
        ExpertDump("NtDeviceIoControlFile input",(char*)&startVcn,sizeof(ULONGLONG));
        iosb.Information = 0; /* JPA not returned in error cases */
        status = NtFsControlFile(hFile,NULL,NULL,0,
            &iosb,FSCTL_GET_RETRIEVAL_POINTERS,
            &startVcn,sizeof(ULONGLONG),
            filemap,FILE_MAP_SIZE);
        ExpertDump("NtDeviceIoControlFile output",(char*)filemap,iosb.Information);
/*
Dump of NtDeviceIoControlFile output 8204 bytes at 0x11b4250 (Windows endian)
0000  20000000 00000000 00000000 00000000      ...............
0010  7a020000 00000000 84660000 00000000     z........f......
0020  07060000 00000000 7db80000 00000000     ........}.......
0030  5e080000 00000000 6cce0000 00000000     ^.......l.......
0040  3f090000 00000000 873e0000 00000000     ?........>......
0050  b60b0000 00000000 51560000 00000000     ........QV......
0060  300e0000 00000000 c8a40000 00000000     0...............
0070  6f100000 00000000 b3d20000 00000000     o...............
0080  0b110000 00000000 cae20000 00000000     ................
*/
        counter ++;
        if(NT_SUCCESS(status)){
            NtWaitForSingleObject(hFile,FALSE,NULL);
            status = iosb.Status;
        }
        if(status != STATUS_SUCCESS && status != STATUS_BUFFER_OVERFLOW){
            /* it always returns STATUS_END_OF_FILE for small files placed inside MFT */
            if(status == STATUS_END_OF_FILE) goto empty_map_detected;
            DebugPrintEx(status,"winx_ftw_dump_file: dump failed for %" WSTR,printablepath(f->path,0));
            goto dump_failed;
        }

        if(ftw_check_for_termination(t,user_defined_data)){
            if(counter > MAX_COUNT)
                DebugPrint("winx_ftw_dump_file: %" WSTR ": infinite main loop?",printablepath(f->path,0));
            /* reset incomplete map */
            goto cleanup;
        }
        
        /* check for an empty map */
        if(!filemap->NumberOfPairs && status != STATUS_SUCCESS){
            DebugPrint("winx_ftw_dump_file: %" WSTR ": empty map of file detected",printablepath(f->path,0));
            goto empty_map_detected;
        }
        
        /* loop through the buffer of number/cluster pairs */
        startVcn = filemap->StartVcn;
        for(i = 0; i < (ULONGLONG)filemap->NumberOfPairs; startVcn = filemap->Pair[i].Vcn, i++){
            /* compressed virtual runs (0-filled) are identified with LCN == -1    */
            if(filemap->Pair[i].Lcn == LLINVALID)
                continue;
            
            /* the following is usual for 3.99 Gb files on FAT32 under XP */
            if(filemap->Pair[i].Vcn == 0){
                DebugPrint("winx_ftw_dump_file: %" WSTR ": wrong map of file detected",printablepath(f->path,0));
                goto dump_failed;
            }
            
            block = (winx_blockmap *)winx_list_insert_item((list_entry **)&f->disp.blockmap,
                (list_entry *)block,sizeof(winx_blockmap));
            if(block == NULL){
                DebugPrint("winx_ftw_dump_file: cannot allocate %u bytes of memory",
                    sizeof(winx_blockmap));
                goto dump_failed;
            }
            block->lcn = filemap->Pair[i].Lcn;
            block->length = filemap->Pair[i].Vcn - startVcn;
            block->vcn = startVcn;
            
            //DebugPrint("VCN = %" LL64 "u, LCN = %" LL64 "u, LENGTH = %" LL64 "u",
            //    (ULONGLONG)block->vcn,(ULONGLONG)block->lcn,(ULONGLONG)block->length);

            f->disp.clusters += block->length;
            if(block == f->disp.blockmap)
                f->disp.fragments ++;
            
            /*
            * Sometimes files have more than one fragment, 
            * but are not fragmented yet. In case of compressed
            * files this happens quite frequently.
            */
            if(block != f->disp.blockmap && \
              block->lcn != (block->prev->lcn + block->prev->length)){
                f->disp.fragments ++;
                f->disp.flags |= WINX_FILE_DISP_FRAGMENTED;
            }
        }
    } while(status != STATUS_SUCCESS);
    /* small directories placed inside MFT have empty list of fragments... */

    /* the dump is completed */
    validate_blockmap(f);
    winx_heap_free(filemap);
    winx_defrag_fclose(hFile);
    return 0;
    
cleanup:
empty_map_detected:
    f->disp.clusters = 0;
    f->disp.fragments = 0;
    f->disp.flags = 0;
    winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
    winx_heap_free(filemap);
    winx_defrag_fclose(hFile);
    return 0;

dump_failed:
    f->disp.clusters = 0;
    f->disp.fragments = 0;
    f->disp.flags = 0;
    winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
    winx_heap_free(filemap);
    winx_defrag_fclose(hFile);
    return (-1);
}

/**
 * @internal
 * @brief Removes resident streams from the file list.
 */
static void ftw_remove_resident_streams(winx_file_info **filelist)
{
    winx_file_info *f, *head, *next = NULL;

    for(f = *filelist; f; f = next){
        head = *filelist;
        next = f->next;
        if(f->disp.fragments == 0){
            winx_heap_free(f->name);
            winx_heap_free(f->path);
            winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
            winx_list_remove_item((list_entry **)(void *)filelist,(list_entry *)f);
        }
        if(*filelist == NULL) break;
        if(next == head) break;
    }
}

/**
 * @brief winx_ftw analog, but optimized
 * for the entire disk scan.
 * @note NTFS is scanned directly through reading
 * MFT records. (No other file system is dealt with)
 */
winx_file_info *winx_scan_disk(char volume_letter, int flags,
        ftw_filter_callback fcb, ftw_progress_callback pcb, ftw_terminator t,
        void *user_defined_data)
{
    winx_file_info *filelist = NULL;
    winx_volume_information v;
    ULONGLONG time;
    
    /* ensure that it will work on w2k */
    volume_letter = winx_toupper(volume_letter);
    
    time = winx_xtime();
    winx_dbg_print_header(0,0,"winx_scan_disk started");
    
    if(flags & WINX_FTW_SKIP_RESIDENT_STREAMS){
        if(!(flags & WINX_FTW_DUMP_FILES)){
            DebugPrint("winx_ftw: WINX_FTW_DUMP_FILES flag"
                " must be set to accept WINX_FTW_SKIP_RESIDENT_STREAMS");
            flags &= ~WINX_FTW_SKIP_RESIDENT_STREAMS;
        }
    }
    
    if(winx_get_volume_information(volume_letter,&v) >= 0 && !strcmp(v.fs_name,"NTFS"))
        filelist = ntfs_scan_disk(volume_letter,flags,fcb,pcb,t,user_defined_data);

    if(flags & WINX_FTW_SKIP_RESIDENT_STREAMS)
        ftw_remove_resident_streams(&filelist);
        
    winx_dbg_print_header(0,0,"winx_scan_disk completed in %" LL64 "u ms",
        (ULONGLONG)(winx_xtime() - time));
    return filelist;
}

/**
 * @brief Releases resources
 * allocated by winx_ftw
 * or winx_scan_disk.
 * @param[in] filelist pointer
 * to list of files.
 */
void winx_ftw_release(winx_file_info *filelist)
{
    winx_file_info *f;

    /* walk through list of files and free allocated memory */
    for(f = filelist; f != NULL; f = f->next){
        if(f->name)
            winx_heap_free(f->name);
        if(f->path)
            winx_heap_free(f->path);
        winx_list_destroy((list_entry **)(void *)&f->disp.blockmap);
        if(f->next == filelist) break;
    }
    winx_list_destroy((list_entry **)(void *)&filelist);
}

/** @} */
