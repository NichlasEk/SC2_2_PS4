#pragma once
#include "net/sc2_euthersphere.h"

/* Re-enter via a new process image so lifted globals, guest threads and graphics
 * objects all start clean. Only a rematch selection crosses the boundary. */
void frontend_set_root(const char *root);
int frontend_resume(sc2_es_selection_t *pick);
int frontend_restart(int rematch);
int sc2_es_rematch(sc2_es_selection_t *pick);
