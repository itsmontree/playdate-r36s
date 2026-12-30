#ifndef CRANKLAB_PDGAMES_H
#define CRANKLAB_PDGAMES_H

#include <stddef.h>

void cranklab_pdgames_init(const char *root_dir);
void cranklab_pdgames_shutdown(void);

/* Drains launcher requests, updates worker status, pushes reply JSON to core.
   Returns 1 and fills out_launch_path when a game is ready to launch. */
int cranklab_pdgames_tick(char *out_launch_path, size_t out_cap);

#endif
