#ifndef SC2_LOBBY_H
#define SC2_LOBBY_H
#include <stdint.h>
#include "frontend.h"
enum { LB_NONE, LB_UP, LB_DOWN, LB_LEFT, LB_RIGHT, LB_OK, LB_BACK, LB_QUIT, LB_NETWORK, LB_DIGIT = 10 };
enum { LB_W = 640, LB_H = 360 };
int hal_lobby_begin(void);
int hal_lobby_frame(const uint32_t *rgba);
void hal_lobby_end(void);
int sc2_frontend(const char *root, int start_in_lobby, const sc2_es_selection_t *resume);
#endif
