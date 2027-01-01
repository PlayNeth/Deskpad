/* sounds: event sounds played as Deskpad plays them: for each argument, an event's (common/evsound.h), a file's ("/...") as
 * when it's asked for, or a wait ("-MS") */
#include "evsound.h"

#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++)
		if (*argv[i] == '/')
			sound_play_file(argv[i]);
		else if (*argv[i] == '-')
			usleep((useconds_t)atoi(argv[i] + 1) * 1000);
		else
			sound_event(argv[i]);
}
