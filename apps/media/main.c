/* deskpad-media: Media Player (files to play), Picture Viewer (--pictures FILE), a thumbnail (--thumbnail IN OUT
 * SIZE, for Explorer and other file managers), or a sound for Explorer's Preview Pane (--about FILE, --play FILE). */
#include "media.h"

#include <libavutil/log.h>
#include <signal.h>
#include <string.h>

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	av_log_set_level(AV_LOG_ERROR);   /* (FFmpeg's warnings aren't the user's business) */
	if (argc > 1 && !strcmp(argv[1], "--thumbnail"))
		return thumb_main(argc - 2, argv + 2);
	if (argc > 1 && !strcmp(argv[1], "--about"))
		return about_main(argc - 2, argv + 2);
	if (argc > 1 && !strcmp(argv[1], "--play"))
		return play_main(argc - 2, argv + 2);
	if (argc > 1 && !strcmp(argv[1], "--pictures"))
		return viewer_main(argc - 2, argv + 2);
	return player_main(argc, argv);
}
