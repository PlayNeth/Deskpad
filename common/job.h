/* A program run in the background (common/job.c): started with its output on a pipe, read in the toolkit's loop
 * a line at a time, told of when it ends. */
#ifndef DESKPAD_JOB_H
#define DESKPAD_JOB_H

typedef struct Job Job;
/* done: ok (it ended with 0; 7-Zip's 1 too: warnings), what it printed (all of it when captured, else its last
   lines) */
typedef void (*JobDone)(int ok, const char *out, void *arg);
/* runs argv (freed here: argv_free) in cwd (NULL: here), its output to out_path (NULL: read). capture: all of it
   kept. on_line: each line as it comes. The tools speak English to it (LC_ALL=C.UTF-8): what they say is read */
Job *job_run(char **argv, const char *cwd, const char *out_path, int capture,
             void (*on_line)(const char *line, void *arg), JobDone done, void *arg);
void job_cancel(Job *j);
int job_cancelled(const Job *j);
int job_status(const Job *j);         /* (in done(): what it exited with; -1: killed) */
void job_wait(Job **pj, int ms);      /* blocks until *pj is no longer this job (its done() clears it), or ms pass */
void argv_free(char **argv);          /* (a malloc'd argv of malloc'd strings) */

#endif
