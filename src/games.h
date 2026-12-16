#pragma once
#include <SDL.h>
#include <stdbool.h>

typedef struct {
	char title[96];      /* from the XBE, or the folder name */
	char sort[96];
	char dir[260];       /* E:\Games\Halo */
	char xbe[300];       /* E:\Games\Halo\default.xbe */
	unsigned title_id;
} Game;

void drives_mount(void);
const char *drive_device(char letter);
int drives_list(char *letters);           /* mounted drive letters, C: excluded */       /* "\Device\Harddisk0\Partition1" or NULL */
bool dos_to_device(const char *dos, char *out, int n);
/* free and total bytes on a drive, asked of the partition itself */
bool drive_space(char letter, unsigned long long *free_bytes, unsigned long long *total_bytes);
unsigned long drive_space_error(void);   /* status code from the last failed drive_space() */

/* games: <drive>:\Games\... ; apps: <drive>:\Apps\... and \Dashboards\... */
int games_scan(Game **out, const char *extra_paths);
int apps_scan(Game **out);

/* cover art for a game: artwork files in its folder, TBox's covers folder,
   then the title image inside the XBE */
SDL_Surface *game_art(const Game *g, const char *covers_dir);
/* true if the game has box art as a file (not just the XBE's title image) */
bool game_has_art_file(const Game *g, const char *covers_dir);
