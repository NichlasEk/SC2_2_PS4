#ifndef SC2_EUTHERSPHERE_H
#define SC2_EUTHERSPHERE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct RecompCpu;

typedef struct {
    char     name[32];
    uint8_t  platform; /* 1=PC, 2=PS4, 3=Linux */
    uint8_t  race;     /* 0=Terran, 1=Protoss, 2=Zerg, 3=Random */
    uint8_t  ready;
    uint8_t  is_host;
} sc2_es_peer_view_t;

typedef struct {
    int      online;
    int      in_match;
    int      starting;
    int      stopped;
    int      is_host;
    int      spectator, has_spectator;
    int      waiting_peer;
    uint32_t peer_id;
    uint32_t room_id;
    uint16_t room_code;
    uint32_t tick;
    uint32_t ping_ms;
    uint8_t  player_count;
    uint8_t  max_players;
    uint8_t  game_speed;  /* 0=Normal, 1=Fast, 2=Faster */
    uint8_t  match_mode;  /* 0=Co-op Mirror, 1=1v1 Melee */
    uint8_t  local_race;
    uint8_t  local_ready;
    char     server_host[48];
    char     map_name[64];
    sc2_es_peer_view_t players[4];
} sc2_es_lobby_snapshot_t;

typedef struct {
    char map[64];
    char ranked_name[19];
    unsigned long long league_id;
    uint32_t rematch;
    uint16_t code;
    uint8_t host, invite, race, speed, coop, spectator, online, quick, watchable;
} sc2_es_selection_t;

/* Called during pairing. Negative cancels, positive toggles ready. */
typedef int (*sc2_es_wait_fn)(const sc2_es_lobby_snapshot_t *state);
int sc2_league_request(int online, const char *request, char reply[4097]);
void sc2_league_disconnect(void);
int sc2_es_ranked(void);
unsigned long long sc2_es_concession_id(void);
int sc2_es_pair(const char *root, const sc2_es_selection_t *selection, sc2_es_wait_fn wait);
const char *sc2_es_pair_error(void);
int sc2_es_replay(const char *root);
void sc2_es_close_replay(void);
int sc2_es_boot_match(const char *root);
void sc2_es_init(void);
void sc2_es_start_offline(void);
void sc2_es_start_ai(int race, int opponent, int difficulty);
void sc2_es_pump(void);
void sc2_es_maybe_hook_netsession(struct RecompCpu *cpu);
void sc2_es_netsession_dispatch(struct RecompCpu *cpu, uint32_t slot);

/* Interactive Multiplayer Lobby controls (used by PS4 overlay) */
int  sc2_es_toggle_connect(void);
void sc2_es_get_lobby(sc2_es_lobby_snapshot_t *out);
void sc2_es_set_race(uint8_t race);
void sc2_es_toggle_ready(void);
void sc2_es_update_settings(const char *map_name, uint8_t speed, uint8_t match_mode);
int  sc2_es_launch_match(void);

/* Compact status & on-screen waiting/sync HUD banner */
void sc2_es_status_line(char *out, size_t cap);
int  sc2_es_hud_banner(char *out, size_t cap); /* returns 0=none, 2=stopped */
int  sc2_es_is_online(void);

int sc2_es_is_lockstep_active(void);
void sc2_es_prepare_skirmish_launch(struct RecompCpu *cpu);
void sc2_es_finalize_skirmish_lobby(struct RecompCpu *cpu, uint32_t lobby_va);

#ifdef __cplusplus
}
#endif

#endif /* SC2_EUTHERSPHERE_H */
