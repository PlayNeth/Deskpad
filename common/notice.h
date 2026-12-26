/* A balloon by the clock, from a program that says something now and then and has no bus of its own to keep open (the ones
 * that do have common/bus.h). Programs that link this: Screenshot, the Recorder, Alarms & Clock. */
#ifndef DESKPAD_NOTICE_H
#define DESKPAD_NOTICE_H

/* app: the program's name; for that many milliseconds (0: until it's closed) */
void notice(const char *app, const char *icon, const char *title, const char *body, int ms);

#endif
