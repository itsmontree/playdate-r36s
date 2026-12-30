#ifndef CRANKLAB_HOME_H
#define CRANKLAB_HOME_H

#include <stddef.h>
#include <stdint.h>

#define CRANKLAB_HOME_NAV_UP     (1 << 0)
#define CRANKLAB_HOME_NAV_DOWN   (1 << 1)
#define CRANKLAB_HOME_NAV_LEFT   (1 << 2)
#define CRANKLAB_HOME_NAV_RIGHT  (1 << 3)
#define CRANKLAB_HOME_NAV_OK     (1 << 4)
#define CRANKLAB_HOME_NAV_BACK   (1 << 5)

void cranklab_home_init(const char *pdhome_path);
void cranklab_home_free(void);
void cranklab_home_set_error(const char *message);

/* Returns 1 and fills out_selected_path when user selects a game to launch. */
int cranklab_home_step(int nav_edges, float crank_delta, float crank_angle_deg,
                       int crank_docked, char *out_selected_path, size_t out_cap);

void cranklab_home_draw(uint32_t *fb, uint32_t black, uint32_t white);
void cranklab_home_audio(int16_t *out_stereo, size_t frames);

#endif
