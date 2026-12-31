/*
 *  UltraDefrag - a powerful defragmentation tool for Windows NT.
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
 * @file udefrag.c
 * @brief Entry point.
 * @addtogroup Engine
 * @{
 */

/*
* Revised by Stefan Pendl, 2010, 2011
* <stefanpe@users.sourceforge.net>
*/

#include "compiler.h"
#include "udefrag-internals.h"

int progress_trigger = 0;

/**
 */
static void dbg_print_header(udefrag_job_parameters *jp)
{
    int os_version;
    int mj, mn;
    char ch;
    winx_time t;

    /* print driver version */
    winx_dbg_print_header(0,0,"*");
    winx_dbg_print_header(0x20,0,"%s",VERSIONINTITLE);

    /* print windows version */
    os_version = winx_get_os_version();
    mj = os_version / 10;
    mn = os_version % 10;
    winx_dbg_print_header(0x20,0,"Windows NT %u.%u",mj,mn);
    
    /* print date and time */
    memset(&t,0,sizeof(winx_time));
    (void)winx_get_local_time(&t);
    winx_dbg_print_header(0x20,0,"[%02i.%02i.%04i at %02i:%02i]",
        (int)t.day,(int)t.month,(int)t.year,(int)t.hour,(int)t.minute);
    winx_dbg_print_header(0,0,"*");
    
    /* force MinGW to export both udefrag_tolower and udefrag_toupper */
    ch = 'a';
    ch = winx_tolower(ch) - winx_toupper(ch);
}

/**
 */
static void dbg_print_footer(udefrag_job_parameters *jp)
{
    winx_dbg_print_header(0,0,"*");
    winx_dbg_print_header(0,0,"Processing of %s: %s",
        jp->volume, (jp->pi.completion_status > 0) ? "succeeded" : "failed");
    winx_dbg_print_header(0,0,"*");
}

/**
 */
static void dbg_print_single_counter(udefrag_job_parameters *jp,ULONGLONG counter,char *name)
{
    ULONGLONG time, seconds;
    double p;
    unsigned int ip;
    char buffer[32];
    char *s;

    time = counter;
    seconds = time / 1000;
    winx_time2str(seconds,buffer,sizeof(buffer));
    time -= seconds * 1000;
    
    if(jp->p_counters.overall_time == 0){
        p = 0.00;
    } else {
        /* conversion to LONGLONG is needed for Win DDK */
        p = (double)(LONGLONG)counter / (double)(LONGLONG)jp->p_counters.overall_time;
    }
    ip = (unsigned int)(p * 10000);
    s = winx_sprintf("%s %" LL64 "ums",buffer,(ULONGLONG)time);
    if(s == NULL){
        DebugPrint(" - %s %-18s %6" LL64 "ums (%u.%02u %%)",name,buffer,(ULONGLONG)time,ip / 100,ip % 100);
    } else {
        DebugPrint(" - %s %-25s (%u.%02u %%)",name,s,ip / 100,ip % 100);
        winx_heap_free(s);
    }
}

/**
 */
static void dbg_print_performance_counters(udefrag_job_parameters *jp)
{
    ULONGLONG time, seconds;
    char buffer[32];
    
    winx_dbg_print_header(0,0,"*");

    time = jp->p_counters.overall_time;
    seconds = time / 1000;
    winx_time2str(seconds,buffer,sizeof(buffer));
    time -= seconds * 1000;
    DebugPrint("volume processing completed in %s %" LL64 "ums:",buffer,(ULONGLONG)time);
    dbg_print_single_counter(jp,jp->p_counters.analysis_time,             "analysis ...............");
    dbg_print_single_counter(jp,jp->p_counters.searching_time,            "searching ..............");
    dbg_print_single_counter(jp,jp->p_counters.moving_time,               "moving .................");
    dbg_print_single_counter(jp,jp->p_counters.temp_space_releasing_time, "releasing temp space ...");
}

/**
 * @brief Delivers progress information to the caller.
 * @note 
 * - completion_status parameter delivers to the caller
 * instead of an appropriate field of jp->pi structure.
 * - If cluster map cell is occupied entirely by MFT zone
 * it will be drawn in light magenta if no files exist there.
 * Otherwise, such a cell will be drawn in different color
 * indicating that something still exists inside the zone.
 * This will help people to realize whether they need to run
 * full optimization or not.
 */
void deliver_progress_info(udefrag_job_parameters *jp,int completion_status)
{
    udefrag_progress_info pi;
    ULONGLONG x, y;
    int k, index, p1, p2;
    unsigned long i;
    int mft_zone_detected;
    int free_cell_detected;
    ULONGLONG maximum, n;
    
    if(jp->cb == NULL)
        return;

    /* make a copy of jp->pi */
    memcpy(&pi,&jp->pi,sizeof(udefrag_progress_info));
    
    /* replace completion status */
    pi.completion_status = completion_status;
    
    /* calculate progress percentage */
    /* conversion to LONGLONG is needed for Win DDK */
    /* so, let's divide both numbers to make safe conversion then */
    x = pi.processed_clusters / 2;
    y = pi.clusters_to_process / 2;
    if(y == 0) pi.percentage = 0.00;
    else pi.percentage = ((double)(LONGLONG)x / (double)(LONGLONG)y) * 100.00;
    
    /* refill cluster map */
    if(jp->pi.cluster_map && jp->cluster_map.array \
      && jp->pi.cluster_map_size == jp->cluster_map.map_size){
        for(i = 0; i < jp->cluster_map.map_size; i++){
            /* check for mft zone to apply special rules there */
            mft_zone_detected = free_cell_detected = 0;
            maximum = 1; /* for jp->cluster_map.opposite_order */
            if(!jp->cluster_map.opposite_order){
                if(i == jp->cluster_map.map_size - 1)
                    maximum = jp->cluster_map.clusters_per_last_cell;
                else
                    maximum = jp->cluster_map.clusters_per_cell;
            }
            if(jp->cluster_map.array[i][MFT_ZONE_SPACE] >= maximum)
                mft_zone_detected = 1;
            if(jp->cluster_map.array[i][FREE_SPACE] >= maximum)
                free_cell_detected = 1;
            if(mft_zone_detected && free_cell_detected){
                jp->pi.cluster_map[i] = MFT_ZONE_SPACE;
            } else {
                maximum = jp->cluster_map.array[i][0];
                index = 0;
                for(k = 1; k < jp->cluster_map.n_colors; k++){
                    n = jp->cluster_map.array[i][k];
                    if(n >= maximum){ /* support of colors precedence  */
                        if(k != MFT_ZONE_SPACE || !mft_zone_detected){
                            maximum = n;
                            index = k;
                        }
                    }
                }
                if(maximum == 0)
                    jp->pi.cluster_map[i] = SYSTEM_SPACE;
                else
                    jp->pi.cluster_map[i] = (char)index;
            }
        }
    }
    
    /* deliver information to the caller */
    jp->cb(&pi,jp->p);
    jp->progress_refresh_time = winx_xtime();
    if(jp->udo.dbgprint_level >= DBG_PARANOID)
        winx_dbg_print_header(0x20,0,"progress update");
        
    if(jp->udo.dbgprint_level >= DBG_DETAILED){
        p1 = (int)(__int64)(pi.percentage * 100.00);
        p2 = p1 % 100;
        p1 = p1 / 100;
        
        if(p1 >= progress_trigger){
            winx_dbg_print_header('>',0,"progress %3u.%02u%% completed, trigger %3u", p1, p2, progress_trigger);
            progress_trigger = (p1 / 10) * 10 + 10;
        }
    }
}

/*
* This technique forces to refresh progress
* indication not so smoothly as desired.
*/
/*
* Another multithreaded technique delivers progress info more smoothly.
*/
static int terminator(void *p)
{
    udefrag_job_parameters *jp = (udefrag_job_parameters *)p;
    int result;

    /* ask caller */
    if(jp->t){
        result = jp->t(jp->p);
        if(result){
            winx_dbg_print_header(0,0,"*");
            winx_dbg_print_header(0x20,0,"termination requested by caller");
            winx_dbg_print_header(0,0,"*");
        }
        return result;
    }

    /* continue */
    return 0;
}

/*
* How statistical data adjusts in all the volume processing routines:
* 1. we calculate a maximum amount of data which may be moved in process
*    and assign this value to jp->pi.clusters_to_process counter
* 2. when we move something, we adjust jp->pi.processed_clusters
* 3. when we skip something, we adjust that counter too
* Therefore, regardless of number of algorithm passes, we'll have
* always a true progress percentage gradually increasing from 0% to 100%.
*
* NOTE: progress over 100% means deeper processing than expected.
* This is not a bug, this is an algorithm feature causing by iterational
* nature of multipass processing.
*/
/*
* Whether there are files in pieces left which could be moved, had they a
* place to go to (those that can't be, or couldn't, are marked).
*/
static int lacks_room(udefrag_job_parameters *jp)
{
    udefrag_fragmented_file *f;

    for(f = jp->fragmented_files; f; f = f->next){
        if(can_defragment(f->f,jp) && !is_mft(f->f,jp)) return 1;
        if(f->next == jp->fragmented_files) break;
    }
    return 0;
}

static DWORD WINAPI start_job(LPVOID p)
{
    udefrag_job_parameters *jp = (udefrag_job_parameters *)p;
    char *action = "analyzing";
    int result = 0;

    /* check job flags */
    if(jp->udo.job_flags & UD_JOB_REPEAT)
        DebugPrint("repeat action until nothing left to move");
    
    /* do the job */
    if(jp->job_type == DEFRAGMENTATION_JOB) action = "defragmenting";
    else if(jp->job_type == FULL_OPTIMIZATION_JOB) action = "optimizing";
    else if(jp->job_type == QUICK_OPTIMIZATION_JOB) action = "quick optimizing";
    else if(jp->job_type == MFT_OPTIMIZATION_JOB) action = "optimizing $mft on";
    winx_dbg_print_header(0,0,"Start %s disk %c:",action,jp->volume_letter);
    (void)winx_vflush(jp->volume_letter); /* flush all file buffers */
    
    /* speedup file searching in optimization */
    if(jp->job_type == FULL_OPTIMIZATION_JOB \
      || jp->job_type == QUICK_OPTIMIZATION_JOB \
      || jp->job_type == MFT_OPTIMIZATION_JOB)
        create_file_blocks_tree(jp);

    switch(jp->job_type){
    case ANALYSIS_JOB:
        result = analyze(jp);
        break;
    case DEFRAGMENTATION_JOB:
        result = defragment(jp);
        break;
    case FULL_OPTIMIZATION_JOB:
    case QUICK_OPTIMIZATION_JOB:
        result = optimize(jp);
        break;
    case MFT_OPTIMIZATION_JOB:
        result = optimize_mft(jp);
        break;
    default:
        result = 0;
        break;
    }

    if(result == 0 && jp->job_type != ANALYSIS_JOB && !jp->moved && lacks_room(jp))
        result = UDEFRAG_NOTHING_MOVED;

    destroy_file_blocks_tree(jp);
    if(jp->job_type != ANALYSIS_JOB)
        release_temp_space_regions(jp);
    
    /* now it is safe to adjust the completion status */
    jp->pi.completion_status = result;
    if(jp->pi.completion_status == 0)
    jp->pi.completion_status ++; /* success */
    
    return 0;
}

/**
 * @brief Destroys list of free regions, 
 * list of files and list of fragmented files.
 */
void destroy_lists(udefrag_job_parameters *jp)
{
    winx_scan_disk_release(jp->filelist);
    winx_release_free_volume_regions(jp->free_regions);
    winx_list_destroy((list_entry **)(void *)&jp->fragmented_files);
    jp->filelist = NULL;
    jp->free_regions = NULL;
}

/**
 * @brief Starts disk analysis/defragmentation/optimization job.
 * @param[in] volume_letter the volume letter.
 * @param[in] job_type one of the xxx_JOB constants, defined in udefrag.h
 * @param[in] flags combination of UD_JOB_xxx and UD_PREVIEW_xxx flags defined in udefrag.h
 * @param[in] cluster_map_size size of the cluster map, in cells.
 * Zero value forces to avoid cluster map use.
 * @param[in] cb address of procedure to be called each time when
 * progress information updates, but no more frequently than
 * specified in UD_REFRESH_INTERVAL environment variable.
 * @param[in] t address of procedure to be called each time
 * when requested job would like to know whether it must be terminated or not.
 * Nonzero value, returned by terminator, forces the job to be terminated.
 * @param[in] p pointer to user defined data to be passed to both callbacks.
 * @return Zero for success, negative value otherwise.
 * @note [Callback procedures should complete as quickly
 * as possible to avoid slowdown of the volume processing].
 */
int udefrag_start_job(char volume_letter,udefrag_job_type job_type,int flags,
        unsigned int cluster_map_size,udefrag_progress_callback cb,
        progress_feedback_callback pf, udefrag_terminator t,void *p)
{
    udefrag_job_parameters jp;
    int result = -1;
    int win_version = winx_get_os_version();
    
    /* initialize the job */
    dbg_print_header(&jp);

    
    memset(&jp,0,sizeof(udefrag_job_parameters));
    jp.filelist = NULL;
    jp.fragmented_files = NULL;
    jp.free_regions = NULL;
    jp.progress_refresh_time = 0;
    
    jp.volume_letter = volume_letter;
    jp.job_type = job_type;
    jp.cb = cb;
    jp.feedback = pf;
    jp.t = t;
    jp.p = p;

    /*jp.progress_router = progress_router;
    jp.termination_router = termination_router;*/
    /* we'll deliver progress info from the current thread */
    jp.progress_router = NULL;
    /* we'll decide whether to kill or not from the current thread */
    jp.termination_router = terminator;

    jp.start_time = jp.p_counters.overall_time = winx_xtime();
    jp.pi.completion_status = 0;
    
    if(get_options(&jp) < 0)
        goto done;
    
    jp.udo.job_flags = flags;

    if(allocate_map(cluster_map_size,&jp) < 0){
        release_options(&jp);
        goto done;
    }
    
    /* set additional privileges for Vista and above */
    if(win_version >= WINDOWS_VISTA){
        (void)winx_enable_privilege(SE_BACKUP_PRIVILEGE);
        
        if(win_version >= WINDOWS_7)
            (void)winx_enable_privilege(SE_MANAGE_VOLUME_PRIVILEGE);
    }
    
    start_job((PVOID)&jp);
    deliver_progress_info(&jp,jp.pi.completion_status);
    DebugPrint("job done, status %d",jp.pi.completion_status);
    destroy_lists(&jp);   /* JPA */
    free_map(&jp);        /* JPA */
    release_options(&jp); /* JPA */

done:
    jp.p_counters.overall_time = winx_xtime() - jp.p_counters.overall_time;
    dbg_print_performance_counters(&jp);
    dbg_print_footer(&jp);
    if(jp.pi.completion_status > 0)
        result = 0;
    else if(jp.pi.completion_status < 0)
        result = jp.pi.completion_status;
    return result;
}

/**
 * @brief Retrieves a human readable error
 * description for ultradefrag error codes.
 * @param[in] error_code the error code.
 * @return A human readable description.
 */
char *udefrag_get_error_description(int error_code)
{
    switch(error_code){
    case UDEFRAG_UNKNOWN_ERROR:
        return "Some unknown internal bug or some\n"
               "rarely arising error has been encountered.";
    case UDEFRAG_FAT_OPTIMIZATION:
        return "FAT disks cannot be optimized\n"
               "because of unmovable directories.";
    case UDEFRAG_W2K_4KB_CLUSTERS:
        return "NTFS disks with cluster size greater than 4 kb\n"
               "cannot be defragmented on Windows 2000 and Windows NT 4.0";
    case UDEFRAG_NO_MEM:
        return "Not enough memory.";
    case UDEFRAG_CDROM:
        return "It is impossible to defragment CDROM drives.";
    case UDEFRAG_REMOTE:
        return "It is impossible to defragment remote disks.";
    case UDEFRAG_ASSIGNED_BY_SUBST:
        return "It is impossible to defragment disks\n"
               "assigned by the \'subst\' command.";
    case UDEFRAG_REMOVABLE:
        return "You are trying to defragment a removable disk.\n"
               "If the disk type was wrongly identified, send\n"
               "a bug report to the author, thanks.";
    case UDEFRAG_UDF_DEFRAG:
        return "UDF disks can neither be defragmented nor optimized,\n"
               "because the file system driver does not support FSCTL_MOVE_FILE.";
    case UDEFRAG_NO_MFT:
        return "MFT can be optimized on NTFS disks only.";
    case UDEFRAG_UNMOVABLE_MFT:
        return "the MFT can't be moved (it's in too many pieces, it may be)";
    case UDEFRAG_DIRTY_VOLUME:
        return "Disk is dirty, run Check Disk to repair it.";
    }
    return "";
}

/** @} */
