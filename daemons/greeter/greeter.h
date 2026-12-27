/* deskpad-greeter: what the login screen (main.c) asks of the login itself, and what it's told back. The login is
 * LightDM's (backend.c, through liblightdm-gobject), or in test mode a pretend one: the users from the password
 * file, any of them let in with the password "test", the power buttons only saying what they'd do. */
#ifndef DESKPAD_GREETER_H
#define DESKPAD_GREETER_H

#include "image.h"

#include <X11/Xlib.h>
#include <stddef.h>

typedef struct {
	char name[256];     /* the login name (any whole: a cut one is another user's) */
	char title[128];    /* what's shown: the real name, else the login */
	char face[1024];    /* their picture's file ("": none known; ~/.face is looked for too) */
	char home[512];
	char session[128];   /* the session they last chose ("": none) */
} GUser;

typedef struct { char key[128], name[128]; } GSession;
typedef struct { char name[64], desc[128]; } GLayout;

enum { POWER_SHUTDOWN, POWER_RESTART, POWER_SUSPEND, POWER_HIBERNATE };

/* connected to LightDM (or, test: pretending to be): 0; else -1 and why, on stderr */
int be_init(int test);
/* the users to list, the sessions to choose from (malloc'd arrays; their counts) */
int be_users(GUser **out);
int be_sessions(GSession **out);
/* the keyboard layouts to offer: `wanted` (layout names, comma-separated), else the one in use and English (US);
   *cur: the one in use (-1: none of them) */
int be_layouts(Display *dpy, const char *wanted, GLayout **out, int *cur);
void be_set_layout(int i);
/* LightDM's hints (lightdm.conf's [Seat] greeter-* settings) */
const char *be_default_session(void);
const char *be_select_user(void);
int be_select_guest(void);
int be_has_guest(void);
int be_manual_login(void);
int be_hide_users(void);
/* who's logging on: a user by name, the guest account (guest), or whoever's typed when asked (name NULL) */
void be_authenticate(const char *name, int guest);
void be_respond(const char *text);
void be_cancel(void);
int be_autologin(void);   /* (-1: LightDM has nobody to log on by itself; what was being asked goes on) */
void be_cancel_autologin(void);   /* (the one LightDM has a timer running for: someone's here) */
/* the authenticated user's session started: 0; else -1 and why (into err) */
int be_start_session(const char *key, char *err, size_t n);
int be_can(int what);
int be_power(int what, char *err, size_t n);

/* the first of these files that's a picture read in a process of its own (faces.c), and done told of it (NULL: none is; freed
   after): one at a time, -1 when one's being read. face_stop: given up, done not told */
int face_read(char paths[][1100], int n, void (*done)(Image *img));
void face_stop(void);

/* told by the backend, in main.c */
void on_prompt(const char *text, int secret);
void on_message(const char *text, int error);
void on_complete(int ok);
void on_users_changed(void);
void on_autologin(void);

#endif
