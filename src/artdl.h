#pragma once
#include <stdbool.h>

/* Downloads front-cover box art from the xemu project's open Xbox database
 * (github.com/xemu-project/xdb), matched by title ID, into covers_dir as
 * <TITLEID>.jpg. Runs on its own thread. */

/* start fetching these title IDs (a copy is taken); ignored if a job is running */
void artdl_start(const unsigned *title_ids, int n, const char *covers_dir);
bool artdl_busy(void);
void artdl_progress(int *done, int *total, int *found);
/* title IDs whose art has just arrived, for the main thread to reload; returns how many */
int artdl_take_finished(unsigned *out, int max);
