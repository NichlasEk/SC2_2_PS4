#pragma once
#include "net/sc2_euthersphere.h"

/* Re-enter via a new process image so lifted globals, guest threads and graphics
 * objects all start clean. Only a rematch selection crosses the boundary. */
extern int frontend_online;
extern int frontend_load_failed;
#ifdef __PS4__
int frontend_recover_load(void);
#endif
void frontend_set_root(const char *root);
int frontend_resume(sc2_es_selection_t *pick);
int frontend_restart(int rematch);
int sc2_es_rematch(sc2_es_selection_t *pick);

int frontend_prepare_ai(const char *map, int player, int opponent, int difficulty);
const char *frontend_script_path(const char *path);
int frontend_ai_map(const char *map);
