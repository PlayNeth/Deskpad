/* sd-bus from whichever provides it: libsystemd, libelogind (systemd-less systems with elogind) or basu (with
 * neither: seatd's). sd-login (which login session a process is in) only comes with the first two:
 * DESKPAD_SD_LOGIN says it's there. */
#ifndef DESKPAD_SDBUS_H
#define DESKPAD_SDBUS_H

#if __has_include(<systemd/sd-bus.h>)
#include <systemd/sd-bus.h>
#elif __has_include(<elogind/sd-bus.h>)
#include <elogind/sd-bus.h>
#elif __has_include(<basu/sd-bus.h>)
#include <basu/sd-bus.h>
#else
#include <sd-bus.h>   /* (the provider's own folder on the include path) */
#endif

#if __has_include(<systemd/sd-login.h>)
#include <systemd/sd-login.h>
#define DESKPAD_SD_LOGIN 1
#elif __has_include(<elogind/sd-login.h>)
#include <elogind/sd-login.h>
#define DESKPAD_SD_LOGIN 1
#elif __has_include(<sd-login.h>)
#include <sd-login.h>
#define DESKPAD_SD_LOGIN 1
#endif

#endif
