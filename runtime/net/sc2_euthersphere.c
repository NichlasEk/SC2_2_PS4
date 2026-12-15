/*
 * SC2_2_PS4 <-> EutherSphere Bridge + Lockstep INetSession Hook (v0.2)
 *
 * Connects StarCraft II (PC & PS4) to an EutherSphere relay/lockstep server
 * and hooks SC2's INetSession (0x02f77054) vtable slots [8, 21, 23] to
 * serialize real SC2 CNetMessage player orders via fn_0132dba0, exchange
 * lockstep bundles via EutherSphere, and deserialize via fn_0132dc00!
 */

#include "sc2_euthersphere.h"
#include "../frontend.h"
#include "euthersphere.h"
#include "../recomp_cpu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern void     recomp_call(RecompCpu *cpu, uint32_t target);
extern uint32_t recomp_heap_alloc(RecompCpu *cpu, uint32_t size, int zero);

#define ES_NETSESSION_TRAMP_BASE 0xF20F0200u
#define ES_CLOCAL_VTBL_VA        0x014a0db8u
#define ES_MATCH_COOP_MIRROR     0u
#define ES_MATCH_MELEE_1V1       1u

static es_client_t *g_es = NULL;
static int          g_es_inited = 0;
static int          g_es_online = 0;
static int          g_es_auto_room = 0;
enum boot_role { BOOT_NONE, BOOT_HOST, BOOT_GUEST, BOOT_WATCH, BOOT_QUICK };
static enum boot_role g_boot_role;
static char g_game_id[ES_MAX_GAME_ID] = "sc2-wol";
static int g_boot_confirmed;
static uint32_t g_rematch;
static sc2_es_selection_t last_match;

int sc2_es_rematch(sc2_es_selection_t *pick) {
    if (!last_match.rematch || last_match.spectator) return 0;
    *pick = last_match;
    return 1;
}
static int g_boot_poll_rooms;
static int g_invite, g_manual_ready, g_has_spectator, g_watchable;
static uint16_t g_join_code;
static uint32_t g_ping_ms;
static const char *g_pair_error;

const char *sc2_es_pair_error(void) { return g_pair_error ? g_pair_error : ""; }

static uint32_t lobby_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000ull + ts.tv_nsec / 1000000);
}
static uint32_t     g_es_peer_id = 0;
static uint32_t     g_es_room_id = 0;
static uint32_t     g_es_host_id = 0;
static uint16_t     g_es_room_code = 0;
static uint8_t      g_es_room_players = 0;
static uint8_t      g_es_room_max = 0;
static uint8_t      g_es_in_match = 0;
static uint8_t      g_es_game_speed = 0;
static uint8_t      g_es_match_mode = 0;
static uint8_t      g_es_local_race = 0;
static uint8_t      g_es_local_ready = 1;
static uint8_t      g_es_local_slot = 0;
static uint32_t     g_es_random_seed = 0;
static int          g_es_env_race = -1;
static int          g_es_env_mode = -1;
static int          g_es_applied_env_prefs = 0;
static char         g_es_map_name[64] = "Campaign/TRaynor01.SC2Map";
static sc2_es_peer_view_t g_es_peers[4];
static int          g_es_match_requested = 0;
static int          g_ls_waiting_peer = 0;
static int          g_es_has_manual_host = 0;
static char         g_es_host[64] = "";
static uint16_t     g_es_port = (uint16_t)ES_DEFAULT_TCP_PORT;
static char         g_es_name[ES_MAX_NAME] =
#ifdef __PS4__
    "PS4_Commander";
#else
    "PC_Commander";
#endif

/* Lockstep state for active INetSession */
static uint32_t     g_es_ns_vtbl = 0;
static uint32_t     g_es_hooked_ns = 0;
static uint32_t     g_ls_tick = 0;
static int          g_ls_turn_sent = 0;
static uint8_t      g_ls_tx_buf[1024];
static uint16_t     g_ls_tx_len = 0;
static uint32_t     g_ls_cmds_sent = 0;
static uint32_t     g_ls_cmds_recv = 0;

/* Online protocol v2 schedules commands five simulation turns ahead.
 * Both players still consume exactly one confirmed bundle per turn. */
#define ONLINE_LEAD 5u
_Static_assert(ONLINE_LEAD < ES_TURN_WINDOW, "turn window too small");
static unsigned g_ls_lead;
static int g_ls_primed;
static es_event_t g_ls_pending;
static const char *g_ls_error;
static uint32_t g_es_ids[2];
static uint32_t g_ls_digest;

/* Hash shared settings and accepted input history, never guest pointers,
 * local camera state or struct padding. This is not a world-state hash. */
static uint32_t ls_initial_digest(void) {
    uint8_t settings[8];
    es_put_u32(settings, g_es_random_seed);
    settings[4] = g_es_match_mode;
    settings[5] = g_es_game_speed;
    settings[6] = g_es_peers[0].race;
    settings[7] = g_es_peers[1].race;
    uint32_t h = es_fnv1a_32(settings, sizeof(settings)) ^ es_fnv1a_32(g_es_map_name, strlen(g_es_map_name));
    return h ? h : 1;
}

static uint32_t ls_next_digest(uint32_t previous, const es_event_t *ev) {
    uint8_t data[16];
    es_put_u32(data, previous);
    es_put_u32(data + 4, ev->u.bundle.tick);
    for (unsigned i = 0; i < 2; ++i) {
        const es_bundle_entry_t *e = &ev->u.bundle.entries[i];
        es_put_u32(data + 8 + 4*i, es_fnv1a_32(e->cmd, e->cmd_len));
    }
    uint32_t h = es_fnv1a_32(data, sizeof(data));
    return h ? h : 1;
}

/* Scratch buffer in guest arena for CBitWriter/CBitReader + wire bytes */
static uint32_t     g_ls_guest_scratch = 0;

static void es_log(const char *msg) {
#ifdef __PS4__
    extern void ps4_trace(const char *msg);
    ps4_trace(msg);
#else
    fprintf(stderr, "%s\n", msg);
#endif
}

static void ls_reset_session(void) {
    g_ls_tick = 0;
    g_ls_digest = 0;
    g_ls_primed = 0;
    g_ls_turn_sent = 0;
    g_ls_tx_len = 0;
    g_ls_pending.type = ES_EVT_NONE;
    g_ls_error = NULL;
    g_ls_cmds_sent = 0;
    g_ls_cmds_recv = 0;
    g_ls_waiting_peer = 0;
    g_es_match_requested = 0;
}

static void ls_fail(const char *reason) {
    if (g_ls_error) return;
    g_ls_error = reason;
    char line[128];
    snprintf(line, sizeof(line), "[euthersphere] STOP tick=%u %s", g_ls_tick, reason);
    es_log(line);
}

static void ls_receive(const es_event_t *ev) {
    if (!g_es_in_match || g_ls_error || ev->u.bundle.tick < g_ls_tick) return;
    if (ev->u.bundle.tick != g_ls_tick || (!g_ls_turn_sent && !(g_ls_lead && g_ls_primed) && g_boot_role != BOOT_WATCH)) {
        ls_fail("UNEXPECTED TURN");
        return;
    }
    if (g_ls_pending.type != ES_EVT_NONE) return;
    if (ev->u.bundle.flags & ES_BUNDLE_FLAG_DESYNC) {
        ls_fail("DESYNC");
        return;
    }
    if (ev->u.bundle.player_count != 2) {
        ls_fail("PLAYER LEFT");
        return;
    }
    for (unsigned i = 0; i < 2; ++i) {
        const es_bundle_entry_t *e = &ev->u.bundle.entries[i];
        if (e->slot != i || !g_es_ids[i] || e->peer_id != g_es_ids[i]) {
            ls_fail("PLAYER CHANGED");
            return;
        }
        for (size_t pos = 0; pos < e->cmd_len;) {
            if (pos + 2 > e->cmd_len) goto invalid;
            unsigned n = es_get_u16(e->cmd + pos);
            pos += 2;
            if (!n || n > 0x384u || pos + n > e->cmd_len) goto invalid;
            pos += n;
        }
    }
    g_ls_pending = *ev;
    return;
invalid:
    ls_fail("INVALID ORDER");
}

/* Private last-game recording. Store the map fingerprint and accepted inputs,
 * never the game binary, network headers or player names. */
static FILE *recording, *playback;

static void record_turn(const es_event_t *ev, uint32_t digest) {
    if (!recording) return;
    uint8_t frame[12 + 2 * sizeof(ev->u.bundle.entries[0].cmd)];
    es_put_u32(frame, ev->u.bundle.tick);
    es_put_u32(frame + 4, digest);
    size_t size = 12;
    for (unsigned i = 0; i < 2; ++i) {
        const es_bundle_entry_t *e = &ev->u.bundle.entries[i];
        es_put_u16(frame + 8 + 2*i, e->cmd_len);
        memcpy(frame + size, e->cmd, e->cmd_len);
        size += e->cmd_len;
    }
    if (fwrite(frame, 1, size, recording) != size ||
        (ev->u.bundle.tick % 32 == 31 && fflush(recording))) {
        es_log("[replay] Recording stopped: write failed");
        fclose(recording);
        recording = NULL;
    }
}

static void replay_turn(void) {
    if (g_ls_error || g_ls_pending.type != ES_EVT_NONE) return;
    uint8_t header[12];
    size_t n = fread(header, 1, sizeof(header), playback);
    if (!n && feof(playback)) {
        ls_fail("REPLAY COMPLETE");
        return;
    }
    if (n != sizeof(header) || es_get_u32(header) != g_ls_tick) goto invalid;
    es_event_t ev = {0};
    ev.type = ES_EVT_LOCKSTEP_BUNDLE;
    ev.u.bundle.tick = g_ls_tick;
    ev.u.bundle.player_count = 2;
    for (unsigned i = 0; i < 2; ++i) {
        es_bundle_entry_t *e = &ev.u.bundle.entries[i];
        e->slot = i;
        e->peer_id = g_es_ids[i];
        e->cmd_len = es_get_u16(header + 8 + 2*i);
        if (e->cmd_len > sizeof(e->cmd) || fread(e->cmd, 1, e->cmd_len, playback) != e->cmd_len)
            goto invalid;
    }
    if (ls_next_digest(g_ls_tick ? g_ls_digest : ls_initial_digest(), &ev) != es_get_u32(header + 4))
        goto invalid;
    ls_receive(&ev);
    return;
invalid:
    ls_fail("INVALID REPLAY TURN");
}

static void parse_host_port(const char *spec) {
    if (!spec || !*spec) return;
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s", spec);
    size_t len = strlen(tmp);
    while (len > 0 && (tmp[len - 1] == '\n' || tmp[len - 1] == '\r' || tmp[len - 1] == ' '))
        tmp[--len] = '\0';
    if (!len) return;

    char *colon = strchr(tmp, ':');
    if (colon) {
        *colon = '\0';
        int p = atoi(colon + 1);
        if (p > 0 && p < 65536) g_es_port = (uint16_t)p;
    }
    if (tmp[0] && strcmp(tmp, "auto") != 0) {
        snprintf(g_es_host, sizeof(g_es_host), "%s", tmp);
        g_es_has_manual_host = 1;
    }
}

static void save_ps4_lobby_prefs(void) {
#ifdef __PS4__
    FILE *f = fopen("/data/sc2/sc2_es_lobby.txt", "wb");
    if (f) {
        fprintf(f, "mode=%u\nrace=%u\nspeed=%u\n",
                (unsigned)g_es_match_mode, (unsigned)g_es_local_race, (unsigned)g_es_game_speed);
        fclose(f);
    }
#endif
}

static void load_config(int *want_autoconnect) {
    *want_autoconnect = 0;
#ifdef __PS4__
    FILE *pf = fopen("/data/sc2/sc2_es_lobby.txt", "r");
    if (pf) {
        char line[64];
        while (fgets(line, sizeof(line), pf)) {
            unsigned v = 0;
            if (sscanf(line, "mode=%u", &v) == 1)  g_es_match_mode = (uint8_t)(v & 3u);
            if (sscanf(line, "race=%u", &v) == 1)  g_es_local_race = (uint8_t)(v & 3u);
            if (sscanf(line, "speed=%u", &v) == 1) g_es_game_speed = (uint8_t)(v & 3u);
        }
        fclose(pf);
    }
    FILE *f = fopen("/data/sc2/euthersphere.txt", "r");
    if (f) {
        char line[128];
        if (fgets(line, sizeof(line), f)) parse_host_port(line);
        if (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' '))
                line[--len] = '\0';
            if (len > 0) snprintf(g_es_name, sizeof(g_es_name), "%s", line);
        }
        if (fgets(line, sizeof(line), f)) {
            if (strstr(line, "autoconnect=1")) *want_autoconnect = 1;
        }
        fclose(f);
    }
#else
    const char *env_host = getenv("EUTHERSPHERE_HOST");
    if (env_host && *env_host) {
        parse_host_port(env_host);
        *want_autoconnect = 1;
    }
    const char *env_name = getenv("EUTHERSPHERE_NAME");
    if (env_name && *env_name) {
        snprintf(g_es_name, sizeof(g_es_name), "%s", env_name);
    }
    const char *env_race = getenv("EUTHERSPHERE_RACE");
    if (env_race && *env_race) {
        if (env_race[0] == 'z' || env_race[0] == 'Z') g_es_env_race = (int)ES_RACE_ZERG;
        else if (env_race[0] == 'p' || env_race[0] == 'P') g_es_env_race = (int)ES_RACE_PROTOSS;
        else if (env_race[0] == 'r' || env_race[0] == 'R') g_es_env_race = (int)ES_RACE_RANDOM;
        else g_es_env_race = (int)ES_RACE_TERRAN;
    }
    const char *env_mode = getenv("EUTHERSPHERE_MODE");
    if (env_mode && *env_mode) {
        if (strstr(env_mode, "skirmish") || strstr(env_mode, "melee") || strstr(env_mode, "1v1"))
            g_es_env_mode = (int)ES_MATCH_MELEE_1V1;
        else
            g_es_env_mode = (int)ES_MATCH_COOP_MIRROR;
    }
#endif
}

static char connected_host[64];
static int open_client(es_client_t *client, int online, const char *name, const char *game) {

    /* Online discovery must never fall back to a normal LAN match.
     * Keep saved LAN preferences intact when switching between routes. */
    uint16_t port = g_es_port;
    snprintf(connected_host, sizeof(connected_host), "%s", g_es_host);
#ifndef __PS4__
    if (online && getenv("EUTHERSPHERE_LOCAL_BRIDGE")) {
        strcpy(connected_host, "127.0.0.1");
        port = 24811;
    } else
#endif
    if (online || !g_es_has_manual_host || !g_es_host[0]) {
        es_server_info_t found[2];
        int n = es_discover_lan(found, 2, online ? 24812 : 0, 500);
        if (n <= 0) {
            es_log(online ? "[euthersphere] No online bridge found" : "[euthersphere] No LAN server found");
            return -1;
        }
        snprintf(connected_host, sizeof(connected_host), "%s", found[0].host);
        port = found[0].tcp_port;
    }

#ifdef __PS4__
    es_platform_t plat = ES_PLATFORM_PS4;
#elif defined(_WIN32)
    es_platform_t plat = ES_PLATFORM_PC_WIN;
#else
    es_platform_t plat = ES_PLATFORM_LINUX;
#endif

    char buf[160];
    snprintf(buf, sizeof(buf), "[euthersphere] Connecting to %s:%u as '%s'...",
             connected_host, port, name);
    es_log(buf);

    if (es_connect(client, connected_host, port, name, game, plat) != 0) {
        es_log("[euthersphere] Connection failed (server unreachable)");
        return -1;
    }
    return 0;
}

/* League traffic uses a separate peer, never the active lockstep stream. */
static es_client_t *profile;
void sc2_league_disconnect(void) {
    if (profile) es_client_destroy(profile);
    profile = NULL;
}

int sc2_league_request(int online, const char *request, char reply[4097]) {
    int ignored, sent = 0;
    if (!profile) {
        if (!g_es_inited) load_config(&ignored);
        profile = es_client_create();
        if (!profile || open_client(profile, online, "League", "league-v1")) goto failed;
    } else {
        if (es_league_request(profile, request)) goto failed;
        sent = 1;
    }
    uint32_t start = lobby_ms();
    while (lobby_ms() - start < 4500) {
        es_event_t e;
        int n = es_poll(profile, &e);
        if (n < 0 || e.type == ES_EVT_ERROR) break;
        if (e.type == ES_EVT_CONNECTED && !sent) {
            if (!(e.u.connected.capabilities & ES_CAP_LEAGUE) || es_league_request(profile, request)) break;
            sent = 1;
        } else if (e.type == ES_EVT_LEAGUE && sent) {
            strcpy(reply, e.u.league);
            return 1;
        }
        struct timespec delay = {0, 5000000};
        nanosleep(&delay, NULL);
    }
failed:
    sc2_league_disconnect();
    return 0;
}

int sc2_es_ranked(void) { return last_match.league_id != 0; }

unsigned long long sc2_es_concession_id(void) {
    return g_es_in_match && !g_ls_error && g_ls_tick >= 100 ? last_match.league_id : 0;
}

static int connect_now(int online) {
    if (!g_es) g_es = es_client_create();
    if (!g_es || open_client(g_es, online, g_es_name, g_game_id)) return -1;
    g_boot_confirmed = g_boot_poll_rooms = 0;
    g_es_auto_room = 1;
    g_es_applied_env_prefs = 0;
    g_es_hooked_ns = 0;
    g_es_room_players = 0;
    g_es_room_id = g_es_host_id = g_es_room_code = 0;
    g_es_in_match = 0;
    memset(g_es_peers, 0, sizeof(g_es_peers));
    ls_reset_session();
    return 0;
}

/* A launcher may supply a default relay even for a solo launch. */
void sc2_es_start_offline(void) {
    g_es_inited = 1;
    g_es_match_mode = 0;
    g_es_env_mode = g_es_env_race = -1;
}

static int ai_difficulty = -1;
static uint8_t ai_race = 1;

void sc2_es_start_ai(int race, int opponent, int difficulty) {
    sc2_es_start_offline();
    g_es_match_mode = ES_MATCH_MELEE_1V1;
    g_es_local_race = race;
    g_es_random_seed = (uint32_t)time(NULL);
    ai_race = opponent;
    ai_difficulty = difficulty;
}

void sc2_es_init(void) {
    if (g_es_inited) return;
    g_es_inited = 1;
    int autoconnect = 0;
    load_config(&autoconnect);
    if (autoconnect) connect_now(0);
}

int sc2_es_toggle_connect(void) {
    if (!g_es_inited) sc2_es_init();
    if (playback) return -1;
    if (g_ls_error || (g_es && es_is_connected(g_es))) {
        es_disconnect(g_es);
        g_es_online = 0;
        g_es_peer_id = 0;
        g_es_room_id = 0;
        g_es_host_id = 0;
        g_es_room_code = 0;
        g_es_room_players = 0;
        g_es_in_match = 0;
        ls_reset_session();
        g_boot_role = BOOT_NONE;
        g_es_env_mode = g_es_env_race = -1;
        g_es_match_mode = g_es_match_requested = 0;
        g_invite = g_join_code = g_manual_ready = 0;
        g_rematch = 0;
        g_boot_confirmed = g_boot_poll_rooms = 0;
        strcpy(g_game_id, "sc2-wol");
        es_log("[euthersphere] Disconnected");
        return 0;
    }
    int dummy = 0;
    load_config(&dummy);
    return connect_now(0) == 0 ? 1 : -1;
}

void sc2_es_pump(void) {
    if (playback) { replay_turn(); return; }
    if (!g_es_inited) sc2_es_init();
    if (!g_es || !es_is_connected(g_es)) return;

    es_event_t ev;
    int drained = 0;
    while (drained++ < 16) {
        /* Keep subsequent bundles in TCP until the simulation consumes this one. */
        if ((g_ls_lead || g_boot_role == BOOT_WATCH) && g_ls_pending.type != ES_EVT_NONE) break;
        int r = es_poll(g_es, &ev);
        if (r == 0) break;
        if (r < 0) {
            if (g_es_in_match) ls_fail("CONNECTION LOST");
            g_es_match_requested = 0;
            g_es_online = 0;
            g_es_room_id = 0;
            g_es_in_match = 0;
            g_es_room_players = 0;
            es_log("[euthersphere] Server connection closed");
            break;
        }
        char msg[200];
        switch (ev.type) {
        case ES_EVT_CONNECTED:
            g_es_online = 1;
            g_es_peer_id = ev.u.connected.peer_id;
            snprintf(msg, sizeof(msg), "[euthersphere] ONLINE! peer=#%u (udp=%u)",
                     g_es_peer_id, ev.u.connected.udp_port);
            es_log(msg);
            if (g_ls_lead && !(ev.u.connected.capabilities & ES_CAP_TURN_WINDOW)) {
                g_pair_error = "UPDATE ONLINE RELAY";
            } else if (g_rematch && !(ev.u.connected.capabilities & ES_CAP_REMATCH)) {
                g_pair_error = "UPDATE RELAY FOR REMATCH";
            } else if (g_boot_role && (g_es_env_mode == ES_MATCH_COOP_MIRROR || g_watchable || g_boot_role == BOOT_WATCH) &&
                !(ev.u.connected.capabilities & ES_CAP_WATCH)) {
                g_pair_error = "UPDATE RELAY FOR WATCHING";
            } else if (g_invite && !(ev.u.connected.capabilities & ES_CAP_INVITE)) {
                g_pair_error = "UPDATE RELAY FOR ROOM CODES";
            } else if (g_boot_role == BOOT_QUICK) {
                g_es_auto_room = 0;
                if (!(ev.u.connected.capabilities & ES_CAP_QUICK))
                    g_pair_error = "UPDATE RELAY FOR QUICK MATCH";
                else if (es_create_room(g_es, "Quick Match", g_game_id, g_es_map_name, NULL,
                                        (es_net_mode_t)(ES_MODE_LOCKSTEP | ES_CREATE_QUICK), 2, 16))
                    g_pair_error = "QUEUE FAILED";
            } else if (g_join_code) {
                g_es_auto_room = 0;
                int rc = g_boot_role == BOOT_WATCH ? es_watch_by_code(g_es, g_join_code, NULL)
                                                  : es_join_room_by_code(g_es, g_join_code, NULL);
                if (rc) g_pair_error = "JOIN FAILED";
            } else if (g_es_auto_room) es_list_rooms(g_es);
            break;

        case ES_EVT_PONG:
            g_ping_ms = lobby_ms() - ev.u.ping_ms;
            if (!g_ping_ms) g_ping_ms = 1;
            break;

        case ES_EVT_ROOM_LIST:
            if (g_es_auto_room && g_es_room_id == 0) {
                g_es_auto_room = 0;
                uint32_t target_room = 0;
                for (uint16_t i = 0; i < ev.u.room_list.count; ++i) {
                    const es_room_info_t *ri = &ev.u.room_list.rooms[i];
                    if (g_boot_role != BOOT_HOST && !strcmp(ri->game_id, g_game_id) &&
                        (!g_boot_role || (ri->match_mode == g_es_env_mode &&
                         !strcmp(ri->map_name, g_es_map_name))) && !ri->in_match &&
                        ri->mode == ES_MODE_LOCKSTEP && ri->max_players == 2 && ri->player_count == 1) {
                        target_room = g_rematch ? ri->room_code : ri->room_id;
                        break;
                    }
                }
                if (target_room) {
                    snprintf(msg, sizeof(msg), "[euthersphere] Joining open SC2 room #%u", target_room);
                    es_log(msg);
                    if (g_rematch) es_join_room_by_code(g_es, (uint16_t)target_room, NULL);
                    else es_join_room(g_es, target_room, NULL);
                } else if (g_boot_role == BOOT_GUEST) {
                    g_boot_poll_rooms = 1;
                } else {
                    es_log("[euthersphere] Creating new SC2 room 'SC2 PS4-PC Lobby'");
                    unsigned flags = ES_MODE_LOCKSTEP | (g_invite ? ES_CREATE_INVITE : 0);
                    if (g_rematch) flags |= ES_CREATE_REMATCH;
                    if (g_invite && (g_es_env_mode == ES_MATCH_COOP_MIRROR || g_watchable)) flags |= ES_CREATE_WATCHABLE;
                    es_create_room(g_es, "SC2 PS4-PC Lobby", g_game_id, g_es_map_name,
                                   NULL, (es_net_mode_t)flags, 2, 16);
                }
            }
            break;

        case ES_EVT_ROOM_STATE: {
            if (g_boot_role == BOOT_QUICK)
                g_boot_role = ev.u.room_state.host_peer_id == g_es_peer_id ? BOOT_HOST : BOOT_GUEST;
            if (g_boot_role && (strcmp(ev.u.room_state.game_id, g_game_id) ||
                strcmp(g_es_map_name, ev.u.room_state.map_name))) {
                g_pair_error = "MAP OR BUILD DOES NOT MATCH";
                break;
            }
            if (g_boot_role == BOOT_GUEST && ev.u.room_state.host_peer_id == g_es_peer_id) {
                g_pair_error = "HOST LEFT";
                if (g_es_in_match) ls_fail("HOST LEFT");
                break;
            }
            uint8_t race = g_es_local_race, speed = g_es_game_speed, mode = g_es_match_mode;
            int changed = g_es_room_id && (strcmp(g_es_map_name, ev.u.room_state.map_name) ||
                speed != ev.u.room_state.game_speed || mode != ev.u.room_state.match_mode);
            if (g_es_in_match && (ev.u.room_state.player_count != 2 ||
                ev.u.room_state.players[0].peer_id != g_es_ids[0] ||
                ev.u.room_state.players[1].peer_id != g_es_ids[1]))
                ls_fail("PLAYER LEFT");
            for (unsigned i = 0; i < 2; ++i)
                g_es_ids[i] = ev.u.room_state.players[i].peer_id;
            g_es_room_id      = ev.u.room_state.room_id;
            g_es_host_id      = ev.u.room_state.host_peer_id;
            g_es_room_code    = ev.u.room_state.room_code;
            g_has_spectator = ev.u.room_state.has_spectator;
            g_es_room_players = ev.u.room_state.player_count;
            g_es_room_max     = ev.u.room_state.max_players;
            g_es_in_match     = ev.u.room_state.in_match;
            g_es_game_speed   = ev.u.room_state.game_speed;
            g_es_match_mode   = ev.u.room_state.match_mode;
            if (ev.u.room_state.map_name[0]) {
                snprintf(g_es_map_name, sizeof(g_es_map_name), "%s", ev.u.room_state.map_name);
            }
            memset(g_es_peers, 0, sizeof(g_es_peers));
            for (uint8_t i = 0; i < g_es_room_players && i < 4u; ++i) {
                snprintf(g_es_peers[i].name, sizeof(g_es_peers[i].name), "%s", ev.u.room_state.players[i].name);
                g_es_peers[i].platform = ev.u.room_state.players[i].platform;
                g_es_peers[i].race     = ev.u.room_state.players[i].race;
                g_es_peers[i].ready    = ev.u.room_state.players[i].ready;
                g_es_peers[i].is_host  = ev.u.room_state.players[i].is_host;
                if (ev.u.room_state.players[i].peer_id == g_es_peer_id) {
                    g_es_local_race  = ev.u.room_state.players[i].race;
                    g_es_local_ready = ev.u.room_state.players[i].ready;
                    g_es_local_slot  = i;
                }
            }
            if (g_boot_role != BOOT_WATCH && !g_es_applied_env_prefs && g_es_room_id != 0) {
                g_es_applied_env_prefs = 1;
                if (g_es_env_race >= 0) race = (uint8_t)g_es_env_race;
                if (g_manual_ready && g_es_local_ready) es_set_ready(g_es, 0);
                if (race != g_es_local_race) es_set_race(g_es, (es_race_t)race);
                if (g_es_host_id == g_es_peer_id) {
                    if (g_es_env_mode >= 0) mode = (uint8_t)g_es_env_mode;
                    const char *map = g_es_map_name;
                    if (mode == ES_MATCH_MELEE_1V1 && strncmp(map, "Melee/", 6))
                        map = "Melee/Simple64_WoL.SC2Map";
                    if (mode != ES_MATCH_MELEE_1V1 && !strncmp(map, "Melee/", 6))
                        map = "Campaign/TRaynor01.SC2Map";
                    es_update_settings(g_es, map, (es_game_speed_t)speed, (es_match_mode_t)mode);
                }
#ifndef __PS4__
                /* Desktop clients have no ready button. */
                else if (!g_manual_ready && !g_es_local_ready) es_set_ready(g_es, 1);
#endif
            }
#ifdef __PS4__
            if (g_boot_role != BOOT_WATCH && changed && !g_es_in_match && g_es_host_id != g_es_peer_id && g_es_local_ready)
                es_set_ready(g_es, 0);
#else
            (void)changed;
#endif
            snprintf(msg, sizeof(msg), "[euthersphere] Room #%u [CODE %u] '%s' (%u/%u players)",
                     g_es_room_id, g_es_room_code, ev.u.room_state.room_name, g_es_room_players, g_es_room_max);
            es_log(msg);
            break;

        }
        case ES_EVT_CHAT:
            snprintf(msg, sizeof(msg), "[euthersphere] CHAT <%s>: %s",
                     ev.u.chat.name, ev.u.chat.text);
            es_log(msg);
            break;

        case ES_EVT_MATCH_STARTED:
            if (!g_boot_role && g_es_match_mode == ES_MATCH_MELEE_1V1) {
                ls_fail("RESTART FOR 1V1");
                break;
            }
            if (g_boot_role && (g_boot_confirmed || ev.u.match_started.room_id != g_es_room_id ||
                ev.u.match_started.player_count != 2 || g_es_match_mode != g_es_env_mode)) {
                ls_fail("INVALID MATCH START");
                break;
            }
            ls_reset_session();
            g_boot_confirmed = 1;
            g_es_in_match = 1;
            g_es_random_seed = ev.u.match_started.random_seed;
            snprintf(msg, sizeof(msg), "[euthersphere] MATCH STARTED room=#%u mode=%s slot=%u seed=0x%08x (LOCKSTEP ACTIVE!)",
                     ev.u.match_started.room_id,
                     g_es_match_mode == ES_MATCH_MELEE_1V1 ? "1v1-SKIRMISH" : "CO-OP-MIRROR",
                     (unsigned)g_es_local_slot, g_es_random_seed);
            es_log(msg);
            break;

        case ES_EVT_LOCKSTEP_BUNDLE:
            ls_receive(&ev);
            break;

        case ES_EVT_DESYNC:
            ls_fail("DESYNC");
            snprintf(msg, sizeof(msg), "[euthersphere] DESYNC at tick=%u (bad peer=#%u)",
                     ev.u.desync.tick, ev.u.desync.bad_peer_id);
            es_log(msg);
            break;

        case ES_EVT_ERROR:
            if (g_boot_role && !g_es_in_match) {
                switch (ev.u.error.code) {
                case ES_ERR_ROOM_NOT_FOUND: g_pair_error = "ROOM NOT FOUND - CHECK CODE"; break;
                case ES_ERR_ROOM_FULL: g_pair_error = "ROOM IS FULL"; break;
                case ES_ERR_MAP_HASH_MISMATCH: g_pair_error = "MAP OR BUILD DOES NOT MATCH"; break;
                case ES_ERR_ALREADY_STARTED: g_pair_error = "MATCH ALREADY STARTED"; break;
                default: g_pair_error = "RELAY REJECTED MATCH"; break;
                }
            }
            g_es_match_requested = 0;
            if (g_es_in_match) ls_fail("SERVER ERROR");
            snprintf(msg, sizeof(msg), "[euthersphere] ERROR %u: %s",
                     ev.u.error.code, ev.u.error.message);
            es_log(msg);
            break;

        default:
            break;
        }
    }
}

/* Keep pre-launch peers separate from clients already simulating a local game.
 * Fingerprint the map inputs that define the starting world, not the artwork. */
static int boot_identity(const char *root, const char *map) {
    static const char *files[] = {"MapInfo", "Objects", "MapScript.galaxy"};
    uint32_t hash = es_fnv1a_32(map, strlen(map));
    int coop = !strncmp(map, "Campaign/", 9);
    unsigned count_files = coop ? 2 : sizeof(files)/sizeof(files[0]);
    for (unsigned i = 0; i < count_files; ++i) {
        char path[1024];
        int n;
        if (!coop) n = snprintf(path, sizeof(path), "%s/Maps/%s/%s", root, map, files[i]);
        else if (!i) n = snprintf(path, sizeof(path), "%s/Campaigns/Liberty.SC2Campaign/Base.SC2Maps", root);
        else n = snprintf(path, sizeof(path), "%s/Maps/%s", root, map);
        if (n < 0 || (size_t)n >= sizeof(path)) return -1;
        FILE *f = fopen(path, "rb");
        if (!f && coop && i == 1) continue; /* Optional loose override. */
        if (!f) return -1;
        uint8_t bytes[4096];
        size_t count;
        while ((count = fread(bytes, 1, sizeof(bytes), f)))
            for (size_t j = 0; j < count; ++j) hash = (hash ^ bytes[j]) * 16777619u;
        int failed = ferror(f);
        fclose(f);
        if (failed) return -1;
        hash = (hash ^ 0xffu) * 16777619u;
    }
    /* Keep delayed input sessions separate from legacy and LAN clients. */
    snprintf(g_game_id, sizeof(g_game_id), coop ? "sc2-wol-coop%u-%08x" : "sc2-wol-start%u-%08x",
             g_ls_lead ? 2u : 1u, hash);
    return 0;
}

static FILE *replay_file(const char *root, const char *mode) {
    char path[1200];
    int n = snprintf(path, sizeof(path), "%s/Users/Last1v1.esr", root);
    return n > 0 && n < (int)sizeof(path) ? fopen(path, mode) : NULL;
}

static void begin_recording(const char *root, const char *identity) {
#ifdef __PS4__
    FILE *off = fopen("/data/sc2/no-replay.flag", "r");
    if (off) {
        fclose(off);
        es_log("[replay] Recording disabled");
        return;
    }
#endif
    uint8_t header[112] = "ESWOL01";
    if (strlen(g_es_map_name) >= 64 || strlen(identity) >= 32) return;
    es_put_u32(header + 8, g_es_random_seed);
    header[12] = g_es_game_speed;
    header[13] = g_es_peers[0].race;
    header[14] = g_es_peers[1].race;
    header[15] = g_es_local_slot;
    memcpy(header + 16, g_es_map_name, strlen(g_es_map_name));
    memcpy(header + 80, identity, strlen(identity));
    recording = replay_file(root, "wb");
    if (recording && fwrite(header, 1, sizeof(header), recording) != sizeof(header)) {
        fclose(recording);
        recording = NULL;
    }
    if (!recording) es_log("[replay] Could not record last match");
}

int sc2_es_replay(const char *root) {
    uint8_t h[112];
    FILE *f = replay_file(root, "rb");
    if (!f) return 0;
    const char *map = (char *)h + 16, *identity = (char *)h + 80;
    if (fread(h, 1, sizeof(h), f) != sizeof(h) || memcmp(h, "ESWOL01", 8) ||
        h[12] > 2 || h[13] > 3 || h[14] > 3 || h[15] > 1 || h[79] || h[111] ||
        strncmp(map, "Melee/", 6) || strstr(map, "..") || strpbrk(map + 6, "/\\\r\n") ||
        fgetc(f) == EOF || fseek(f, sizeof(h), SEEK_SET)) goto bad;
    g_ls_lead = !strncmp(identity, "sc2-wol-start2-", 15) ? ONLINE_LEAD : 0;
    if (boot_identity(root, map) || strcmp(identity, g_game_id)) goto bad;
    char args[128];
    uint32_t seed = es_get_u32(h + 8) & 0x7fffffffu;
    snprintf(args, sizeof(args), "-run %s -fixedseed %u", map, seed ? seed : 1);
    if (setenv("SC2_ARGS", args, 1)) goto bad;
    playback = f;
    ls_reset_session();
    g_es_inited = g_es_online = g_es_in_match = g_boot_confirmed = 1;
    g_boot_role = BOOT_WATCH;
    g_es_room_id = g_es_host_id = g_es_ids[0] = 1;
    g_es_room_players = g_es_room_max = g_es_ids[1] = 2;
    g_es_peer_id = 0;
    g_es_env_mode = g_es_match_mode = ES_MATCH_MELEE_1V1;
    g_es_random_seed = es_get_u32(h + 8);
    g_es_game_speed = h[12];
    g_es_peers[0].race = h[13];
    g_es_peers[1].race = h[14];
    g_es_local_slot = h[15];
    g_es_local_race = g_es_peers[g_es_local_slot].race;
    strcpy(g_es_map_name, map);
    es_log("[replay] Playing local 1v1");
    return 1;
bad:
    fclose(f);
    return 0;
}

void sc2_es_close_replay(void) {
    if (recording) fclose(recording);
    if (playback) fclose(playback);
    recording = playback = NULL;
}

/* Called before the guest command line is copied into the game arena. */
int sc2_es_boot_match(const char *root) {
    const char *args = getenv("SC2_ARGS");
    if (!args || strncmp(args, "-run Melee/", 11)) return 0;
    int autoconnect = 0;
    load_config(&autoconnect);
#ifdef __PS4__
    if (g_es_match_mode != ES_MATCH_MELEE_1V1) return 0;
    FILE *legacy = fopen("/data/sc2/legacy_lockstep.flag", "rb");
    if (!legacy) return 2;  /* Interactive lobby after HAL startup. */
    fclose(legacy);
    g_boot_role = BOOT_HOST;
#else
    const char *role = getenv("EUTHERSPHERE_ROLE");
    if (!autoconnect || !role || g_es_env_mode != ES_MATCH_MELEE_1V1) return 0;
    if (!strcmp(role, "host")) g_boot_role = BOOT_HOST;
    else if (!strcmp(role, "guest")) g_boot_role = BOOT_GUEST;
    else return 0;
#endif
    sc2_es_selection_t choice = {0};
    if (strlen(args + 5) >= sizeof(choice.map)) return -1;
    strcpy(choice.map, args + 5);
    choice.host = g_boot_role == BOOT_HOST;
    choice.race = g_es_env_race >= 0 ? (uint8_t)g_es_env_race : g_es_local_race;
    choice.speed = g_es_game_speed;
    return sc2_es_pair(root, &choice, NULL);
}

int sc2_es_pair(const char *root, const sc2_es_selection_t *choice, sc2_es_wait_fn wait) {
    int ignored;
    if (!g_es_inited) load_config(&ignored);
    if (*choice->ranked_name) snprintf(g_es_name, sizeof(g_es_name), "%s", choice->ranked_name);
    g_pair_error = NULL;
    g_ping_ms = 0;
    g_has_spectator = 0;
    g_es_inited = 1;
    g_manual_ready = wait != NULL;
    g_ls_lead = choice->online ? ONLINE_LEAD : 0;
    g_boot_role = choice->quick ? BOOT_QUICK : choice->spectator ? BOOT_WATCH : choice->host ? BOOT_HOST : BOOT_GUEST;
    g_es_local_ready = 0;
    g_es_local_slot = 0;
    g_invite = choice->invite;
    g_watchable = choice->watchable;
    g_rematch = choice->rematch;
    g_join_code = !g_rematch && g_invite && !choice->host ? choice->code : 0;
    g_es_env_mode = choice->coop ? ES_MATCH_COOP_MIRROR : ES_MATCH_MELEE_1V1;
    g_es_env_race = g_es_local_race = choice->race;
    g_es_game_speed = choice->speed;
    const char *map = choice->map;
    if (!g_rematch && g_invite && !choice->host && (g_join_code < 1000 || g_join_code > 9999)) {
        g_pair_error = "ENTER FOUR DIGITS";
        goto failed;
    }
    if (choice->spectator && (!choice->invite || choice->host)) goto failed;
    if (choice->coop && (!choice->invite || strncmp(map, "Campaign/", 9))) goto failed;
    if (strlen(map) >= sizeof(g_es_map_name) || boot_identity(root, map)) {
        g_pair_error = "MAP FILES MISSING";
        goto failed;
    }
    char identity[ES_MAX_GAME_ID];
    strcpy(identity, g_game_id);
    if (g_rematch) {
        uint32_t map_id = es_fnv1a_32(g_game_id, strlen(g_game_id));
        snprintf(g_game_id, sizeof(g_game_id), "sc2-next-%08x-%08x", map_id, g_rematch);
    }
    strcpy(g_es_map_name, map);
    g_es_match_mode = (uint8_t)g_es_env_mode;
    if (connect_now(choice->online)) {
        g_pair_error = choice->online ? "NO ONLINE BRIDGE - START EUTHERPORT ON YOUR LAN"
                                      : "NO LAN SERVER - START A LAN RELAY";
        goto failed;
    }
    es_log("[euthersphere] Waiting for matching pair before loading map");
    struct timespec delay = {0, 10000000};
    unsigned limit = !wait && g_boot_role == BOOT_HOST ? 1500 : 90000;
    uint32_t began = lobby_ms(), last_ping = began - 1500;
    for (unsigned i = 0; i < limit; ++i) {
        sc2_es_pump();
        if (g_pair_error || !es_is_connected(g_es) || g_ls_error || strcmp(map, g_es_map_name)) goto failed;
        if (wait && !g_boot_confirmed) {
            uint32_t now = lobby_ms();
            if (!g_es_online && now - began > 8000) { g_pair_error = "RELAY TIMEOUT"; goto failed; }
            if (g_es_online && now - last_ping >= 1500) {
                if (es_ping(g_es, now)) goto failed;
                last_ping = now;
            }
            sc2_es_lobby_snapshot_t state;
            sc2_es_get_lobby(&state);
            int action = wait(&state);
            if (action < 0) { g_pair_error = ""; goto failed; }
            if (action > 0 && state.room_id && !state.starting) sc2_es_toggle_ready();
        }
        if (g_boot_confirmed && g_es_in_match) {
            char line[160];
            uint32_t seed = g_es_random_seed & 0x7fffffffu;
            if (!seed) seed = 1;
            snprintf(line, sizeof(line), "-run %s -fixedseed %u", g_es_map_name, seed);
            if (setenv("SC2_ARGS", line, 1)) goto failed;
            if (!choice->coop && !choice->spectator) begin_recording(root, identity);
            last_match = *choice;
            last_match.host = g_boot_role == BOOT_HOST;
            if (choice->quick) last_match.ranked_name[0] = 0;
            last_match.quick = 0;
            last_match.speed = g_es_game_speed;
            last_match.rematch = g_es_random_seed ^ ((uint32_t)g_es_room_code << 16);
            if (!last_match.rematch) last_match.rematch = 1;
            snprintf(line, sizeof(line), "[euthersphere] BOOT room=%u slot=%u id=%s fixedseed=%u",
                     g_es_room_code, g_es_local_slot, g_game_id, seed);
            es_log(line);
            return 1;
        }
        if (g_boot_poll_rooms && i % 25 == 0) {
            g_boot_poll_rooms = 0;
            g_es_auto_room = 1;
            if (es_list_rooms(g_es)) goto failed;
        }
        if (g_boot_role == BOOT_HOST && g_es_match_mode == g_es_env_mode &&
            g_es_room_players == 2 && g_es_peers[0].ready && g_es_peers[1].ready &&
            !g_es_match_requested && sc2_es_launch_match() != 0) goto failed;
        nanosleep(&delay, NULL);
    }
failed:
    if (!g_pair_error) g_pair_error = "PAIRING ENDED - TRY AGAIN";
    g_es_env_mode = g_es_env_race = -1;
    g_es_match_mode = g_es_match_requested = 0;
    g_invite = g_join_code = g_manual_ready = 0;
    g_rematch = 0;
    es_log("[euthersphere] start cancelled - no matching pair");
    if (g_es) es_disconnect(g_es);
    g_boot_confirmed = g_boot_poll_rooms = 0;
    memset(g_es_peers, 0, sizeof(g_es_peers));
    g_es_online = g_es_in_match = g_es_room_players = 0;
    g_es_room_id = g_es_host_id = g_es_room_code = 0;
    g_boot_role = BOOT_NONE;
    strcpy(g_game_id, "sc2-wol");
    ls_reset_session();
    return -1;
}

void sc2_es_maybe_hook_netsession(RecompCpu *cpu) {
    if (!g_es_online || g_es_room_id == 0) return;

    /* NEVER hook the Main Menu 3D background's INetSession!
     * GlueUI (0x019322a0) flags bit 0 (0x1) is 1 in menus/loading and 0 once in-game. */
    uint32_t glue = mem_r32(cpu, 0x019322a0u);
    if (glue >= 0x10000u && glue + 480u <= cpu->mem_size) {
        uint32_t gflags = mem_r32(cpu, glue + 472u);
        if ((gflags & 0x1u) != 0u) {
            g_es_hooked_ns = 0;
            return;
        }
    }

    uint32_t ns = mem_r32(cpu, 0x02f77054u);
    if (ns < 0x10000u || ns + 0x1e4u > cpu->mem_size) {
        g_es_hooked_ns = 0;
        return;
    }

#ifndef __PS4__
    /* Desktop has no lobby controls. PS4 hosts explicitly launch from the overlay. */
    if (!g_es_in_match && !g_es_match_requested && g_es_host_id == g_es_peer_id)
        sc2_es_launch_match();
#endif

    uint32_t vtbl = mem_r32(cpu, ns);
    if (g_es_ns_vtbl && vtbl == g_es_ns_vtbl) {
        /* Reconnect and menu transitions can reuse an already hooked session. */
        g_es_hooked_ns = ns;
        return;
    }
    if (vtbl == ES_CLOCAL_VTBL_VA) {
        if (!g_es_ns_vtbl) {
            g_es_ns_vtbl = recomp_heap_alloc(cpu, 32u * 4u, 1);
            for (uint32_t i = 0; i < 32u; ++i) {
                uint32_t orig_fn = mem_r32(cpu, ES_CLOCAL_VTBL_VA + i * 4u);
                if (i == 8u || i == 21u || i == 22u || i == 23u || i == 28u) {
                    mem_w32(cpu, g_es_ns_vtbl + i * 4u, ES_NETSESSION_TRAMP_BASE + i * 4u);
                } else {
                    mem_w32(cpu, g_es_ns_vtbl + i * 4u, orig_fn);
                }
            }
        }
        if (!g_ls_guest_scratch) {
            g_ls_guest_scratch = recomp_heap_alloc(cpu, 0x800u, 1); /* writer/reader + 900B wire buf */
        }
        mem_w32(cpu, ns, g_es_ns_vtbl);
        if (g_es_hooked_ns != ns) {
            g_es_hooked_ns = ns;
            char msg[128];
            snprintf(msg, sizeof(msg), "[euthersphere-lockstep] Hooked INetSession 0x%08x (vtbl 0x%08x)", ns, g_es_ns_vtbl);
            es_log(msg);
        }
    }
}

/* Serialize an SC2 CNetMessage into out_bytes[max_len] using SC2's own fn_0132dba0 */
static uint16_t serialize_sc2_msg(RecompCpu *cpu, uint32_t msg_ptr, uint8_t *out_bytes, uint16_t max_len) {
    if (!g_ls_guest_scratch || !msg_ptr || max_len < 4u) return 0;
    uint32_t writer_va = g_ls_guest_scratch;
    uint32_t buf_va    = g_ls_guest_scratch + 0x40u;
    uint32_t cap       = max_len > 0x384u ? 0x384u : max_len;

    memset(cpu->mem + writer_va, 0, 0x40u);
    memset(cpu->mem + buf_va, 0, cap);

    uint32_t saved_ecx = cpu->ecx, saved_edx = cpu->edx, saved_eax = cpu->eax;

    /* CBitWriter init: vtbl=0x0148ca24 -> fn_00bf2100(writer, buf, cap) */
    mem_w32(cpu, writer_va, 0x0148ca24u);
    push32(cpu, cap);
    push32(cpu, buf_va);
    cpu->ecx = writer_va;
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, 0x00bf2100u);

    mem_w32(cpu, writer_va + 0u,  0x014a0ca8u);
    mem_w32(cpu, writer_va + 16u, buf_va);
    mem_w32(cpu, writer_va + 20u, cap);

    /* Serialize CGameEvent (Move/Attack/Build/Train): fn_0132c780(ecx=writer, edx=msg_ptr, arg0=0) */
    push32(cpu, 0u);
    cpu->edx = msg_ptr;
    cpu->ecx = writer_va;
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, 0x0132c780u);

    /* Flush bitstream: fn_00bf20d0(ecx=writer) */
    cpu->ecx = writer_va;
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, 0x00bf20d0u);

    uint32_t bit_len = mem_r32(cpu, writer_va + 12u);
    uint32_t byte_len = (bit_len + 7u) >> 3;
    if (byte_len > cap) byte_len = 0;
    if (byte_len > 0) memcpy(out_bytes, cpu->mem + buf_va, byte_len);

    cpu->ecx = saved_ecx; cpu->edx = saved_edx; cpu->eax = saved_eax;
    return (uint16_t)byte_len;
}

static void ls_queue_order(RecompCpu *cpu, uint32_t msg_ptr) {
    if (g_boot_role == BOOT_WATCH) return;
    if (g_ls_error) return;
    uint8_t wire[0x384];
    uint16_t n = serialize_sc2_msg(cpu, msg_ptr, wire, sizeof(wire));
    if (!n) {
        ls_fail("ORDER ENCODE FAILED");
        return;
    }
    if (g_ls_tx_len + 2u + n > sizeof(g_ls_tx_buf)) {
        ls_fail("TURN BUFFER FULL");
        return;
    }
    es_put_u16(g_ls_tx_buf + g_ls_tx_len, n);
    memcpy(g_ls_tx_buf + g_ls_tx_len + 2u, wire, n);
    g_ls_tx_len += 2u + n;
    ++g_ls_cmds_sent;
}

/* Deserialize raw wire bytes via SC2's own fn_0132dc00 and push onto rxQueue (session + 0x1cc) */
static int deserialize_and_push_sc2_msg(RecompCpu *cpu, uint32_t session_va,
                                         const uint8_t *in_bytes, uint16_t byte_len, uint8_t slot) {
    if (!g_ls_guest_scratch || !in_bytes || byte_len == 0 || byte_len > 0x384u) return 0;
    int ok = 0;
    uint32_t reader_va  = g_ls_guest_scratch + 0x400u;
    uint32_t out_ptr_va = g_ls_guest_scratch + 0x430u;
    uint32_t buf_va     = g_ls_guest_scratch + 0x440u;

    memset(cpu->mem + reader_va, 0, 0x40u);
    memcpy(cpu->mem + buf_va, in_bytes, byte_len);

    uint32_t saved_ecx = cpu->ecx, saved_edx = cpu->edx, saved_eax = cpu->eax;

    /* CBitReader init: vtbl=0x0148ca38 -> fn_00bf2100(reader, buf, byte_len) */
    mem_w32(cpu, reader_va, 0x0148ca38u);
    mem_w32(cpu, out_ptr_va, 0u);
    push32(cpu, (uint32_t)byte_len);
    push32(cpu, buf_va);
    cpu->ecx = reader_va;
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, 0x00bf2100u);

    /* Deserialize CGameEvent: fn_0132cef0(ecx=reader, edx=&out_msg, arg0=0) -> eax==0 on success */
    push32(cpu, 0u);
    cpu->edx = out_ptr_va;
    cpu->ecx = reader_va;
    push32(cpu, RECOMP_RETURN_SENTINEL);
    recomp_call(cpu, 0x0132cef0u);

    uint32_t out_msg = mem_r32(cpu, out_ptr_va);
    if (cpu->eax == 0u && out_msg >= 0x10000u && out_msg + 0x20u <= cpu->mem_size) {
        /* Execute remote command via CGameSession:
         *  - CO-OP MIRROR: fn_00a16070(gs, out_msg) shares Player 1 control between PC & PS4.
         *  - 1V1 SKIRMISH: stamp remote player's exact slot & playerId (slot + 1) and enqueue
         *    via fn_00a15ee0(gs, out_msg) so P1 & P2 command separate bases & armies! */
        uint32_t gs = mem_r32(cpu, 0x01777020u);
        if (gs >= 0x10000u && gs + 0x13700u <= cpu->mem_size) {
            if (g_es_match_mode == ES_MATCH_MELEE_1V1) {
                uint32_t cur_turn = mem_r32(cpu, gs + 0x111d4u);
                mem_w32(cpu, out_msg + 28u, cur_turn);
                mem_w8(cpu, out_msg + 24u, 0u);
                mem_w8(cpu, out_msg + 25u, (uint8_t)(slot + 1u));
                push32(cpu, out_msg);
                cpu->ecx = gs;
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, 0x00a15ee0u);
            } else {
                push32(cpu, out_msg);
                cpu->ecx = gs;
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, 0x00a16070u);
            }
        } else {
            mem_w8(cpu, out_msg + 0x18u, slot);
            push32(cpu, out_msg);
            cpu->ecx = session_va + 0x1ccu;
            push32(cpu, RECOMP_RETURN_SENTINEL);
            recomp_call(cpu, 0x00ed5650u);
        }
        ok = 1;

        /* Release local refcount from fn_0132dc00 (fn_00ed5650 took its own ref) */
        uint32_t rc = mem_r32(cpu, out_msg + 20u) - 1u;
        mem_w32(cpu, out_msg + 20u, rc);
        if (rc == 0u) {
            uint32_t rvtbl = mem_r32(cpu, out_msg + 16u);
            uint32_t dtor  = mem_r32(cpu, rvtbl + 4u);
            cpu->ecx = out_msg + 16u;
            push32(cpu, RECOMP_RETURN_SENTINEL);
            recomp_call(cpu, dtor);
        }
    }

    cpu->ecx = saved_ecx; cpu->edx = saved_edx; cpu->eax = saved_eax;
    return ok;
}

static void flush_local_turn_to_server(void) {
    if (!g_es_in_match || g_ls_turn_sent || g_ls_error) return;
    if (!g_ls_tick) g_ls_digest = ls_initial_digest();
    if (g_boot_role == BOOT_WATCH) return;
    if (!g_ls_primed) {
        /* Only the opening turns are empty. No later input is predicted.
         * Hash t is compared with the other player's hash t at t + lead. */
        for (unsigned i = 0; i < g_ls_lead; ++i) {
            if (es_send_lockstep_turn(g_es, i, g_ls_digest, NULL, 0) != 0)
                goto failed;
        }
        es_log("[euthersphere] Initial turn window sent");
        g_ls_primed = 1;
    }
    if (es_send_lockstep_turn(g_es, g_ls_tick + g_ls_lead, g_ls_digest, g_ls_tx_buf, g_ls_tx_len) != 0)
        goto failed;
    g_ls_tx_len = 0;
    g_ls_turn_sent = 1;
    return;
failed:
    /* A partial TCP frame cannot be retried on this stream. */
    ls_fail("SEND FAILED");
    es_disconnect(g_es);
    g_es_online = 0;
}

int sc2_es_is_lockstep_active(void) {
    /* Wait until the map has actually created & hooked INetSession (g_es_hooked_ns != 0)
     * so SC2 never stalls on the loading screen waiting for Battle.net LoadingComplete! */
    return g_es_hooked_ns && (g_ls_error || (g_es_online && g_es_in_match && g_es_room_players == 2u));
}

void sc2_es_netsession_dispatch(RecompCpu *cpu, uint32_t slot) {
    /* If not in an active 2+ player EutherSphere lockstep match, pass straight through to CLocalNetSession! */
    int lockstep_active = sc2_es_is_lockstep_active();

    if (slot == 28u) {
        /* vtable[28]: GetLocalUserId() — CLocalNetSession local userId is always 0.
         * In 1v1 Skirmish, patch_slot_table() assigns userId=0 to Slot 0 (Host) or Slot 1 (Guest)! */
        recomp_call(cpu, 0x00ed52e0u);
        return;
    }

    if (slot == 22u) {
        /* vtable[22]: SendGameCommands(CNetMessageQueue *list) — real gameplay orders (Move, Attack, Build, Train)!
         * Called by CGameSession when IsLocalSinglePlayer() (0x00a162c0) returns 0. */
        uint32_t list_va    = mem_r32(cpu, cpu->esp + 4u);
        if (list_va >= 0x10000u && list_va + 8u <= cpu->mem_size && g_ls_guest_scratch) {
            uint32_t out_msg_va = g_ls_guest_scratch + 0x7f0u;
            for (int iter = 0; iter < 64 && mem_r32(cpu, list_va) != 0u; ++iter) {
                mem_w32(cpu, out_msg_va, 0u);
                uint32_t saved_ecx = cpu->ecx;
                cpu->ecx = list_va;
                push32(cpu, out_msg_va);
                push32(cpu, RECOMP_RETURN_SENTINEL);
                recomp_call(cpu, 0x00ed5680u); /* CNetMessageQueue::Pop(&out_msg) */
                cpu->ecx = saved_ecx;

                uint32_t msg_ptr = mem_r32(cpu, out_msg_va);
                if (msg_ptr >= 0x10000u && msg_ptr + 0x20u <= cpu->mem_size) {
                    /* Online orders are applied once, on relay echo, in slot order. */
                    if (lockstep_active) ls_queue_order(cpu, msg_ptr);
                    uint32_t gs = mem_r32(cpu, 0x01777020u);
                    if (!lockstep_active && gs >= 0x10000u && gs + 0x13700u <= cpu->mem_size) {
                        uint32_t saved_ecx2 = cpu->ecx;
                        cpu->ecx = gs;
                        push32(cpu, msg_ptr);
                        push32(cpu, RECOMP_RETURN_SENTINEL);
                        recomp_call(cpu, 0x00a16070u);
                        cpu->ecx = saved_ecx2;
                    }
                    /* Release refcount held by local_list (fn_00a16070 took its own ref) */
                    uint32_t rc = mem_r32(cpu, msg_ptr + 20u) - 1u;
                    mem_w32(cpu, msg_ptr + 20u, rc);
                    if (rc == 0u) {
                        uint32_t saved_ecx3 = cpu->ecx;
                        uint32_t rvtbl = mem_r32(cpu, msg_ptr + 16u);
                        uint32_t dtor  = mem_r32(cpu, rvtbl + 4u);
                        cpu->ecx = msg_ptr + 16u;
                        push32(cpu, RECOMP_RETURN_SENTINEL);
                        recomp_call(cpu, dtor);
                        cpu->ecx = saved_ecx3;
                    }
                }
            }
        }
        /* Pop ret + 1 stack arg (thiscall ret 4) */
        cpu->esp += 8u;
        return;
    }

    if (slot == 23u) {
        /* vtable[23]: SendCommand(BitMask *targets, CNetMessage *msg) */
        if (!lockstep_active) {
            recomp_call(cpu, 0x00ed5340u);
            return;
        }
        uint32_t msg_ptr = mem_r32(cpu, cpu->esp + 8u);
        if (msg_ptr >= 0x10000u && msg_ptr + 0x20u <= cpu->mem_size) {
            ls_queue_order(cpu, msg_ptr);
        }
        /* Pop ret + 2 stack args (thiscall) */
        cpu->esp += 12u;
        return;
    }

    if (slot == 21u) {
        /* vtable[21]: CommitLocalTurn(arg0) */
        if (lockstep_active) flush_local_turn_to_server();
        recomp_call(cpu, 0x00ed52d0u);
        return;
    }

    if (slot == 8u) {
        /* vtable[8]: AdvanceTurn(activeMask, readyMask, syncMask, latencies, out_turn_ms) */
        if (!lockstep_active) {
            recomp_call(cpu, 0x00ed5400u);
            return;
        }
        sc2_es_pump();
        if (!g_ls_turn_sent) flush_local_turn_to_server();

        if (g_ls_error || g_ls_pending.type == ES_EVT_NONE) goto wait_for_turn;
        uint32_t session_va = cpu->ecx;
        const es_event_t *b = &g_ls_pending;
        for (unsigned i = 0; i < 2; ++i) {
            const es_bundle_entry_t *e = &b->u.bundle.entries[i];
            uint8_t dst = g_es_match_mode == ES_MATCH_MELEE_1V1 ? e->slot : 0u;
            for (size_t pos = 0; pos < e->cmd_len;) {
                uint16_t n = es_get_u16(e->cmd + pos);
                pos += 2;
                if (!deserialize_and_push_sc2_msg(cpu, session_va, e->cmd + pos, n, dst)) {
                    ls_fail("ORDER DECODE FAILED");
                    goto wait_for_turn;
                }
                if (e->peer_id != g_es_peer_id) ++g_ls_cmds_recv;
                pos += n;
            }
        }
        g_ls_digest = ls_next_digest(g_ls_digest, b);
        record_turn(b, g_ls_digest);
        g_ls_pending.type = ES_EVT_NONE;
        g_ls_waiting_peer = 0;
        ++g_ls_tick;
        g_ls_turn_sent = 0;
        if (g_ls_tick == 1u || (g_ls_tick % 100u) == 0u) {
            char logb[128];
            snprintf(logb, sizeof(logb), "[euthersphere-lockstep] Synced tick=%u inputs=%08x (tx_cmds=%u rx_cmds=%u)",
                     g_ls_tick, g_ls_digest, g_ls_cmds_sent, g_ls_cmds_recv);
            es_log(logb);
        }

        /* Advance CLocalNetSession normally (returns 1) */
        recomp_call(cpu, 0x00ed5400u);
        return;

wait_for_turn: {
            g_ls_waiting_peer = 1;
            /* Temporarily clear session->active (+8) and delegate to CLocalNetSession::AdvanceTurn
             * so all 5 out-params (bitmasks, latencies[0xc0], turn_ms) are properly initialized and
             * eax=0 is returned with exact stack cleanup! */
            uint32_t session_va = cpu->ecx;
            uint32_t saved_act = mem_r32(cpu, session_va + 8u);
            mem_w32(cpu, session_va + 8u, 0u);
            recomp_call(cpu, 0x00ed5400u);
            mem_w32(cpu, session_va + 8u, saved_act);
            return;
        }
    }

    /* Fallback: forward any other slot to CLocalNetSession */
    if (slot < 32u) {
        uint32_t orig_fn = mem_r32(cpu, ES_CLOCAL_VTBL_VA + slot * 4u);
        recomp_call(cpu, orig_fn);
    } else {
        cpu->esp += 4u;
    }
}

void sc2_es_get_lobby(sc2_es_lobby_snapshot_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->online       = g_es_online;
    out->in_match     = g_es_in_match;
    out->starting     = g_es_match_requested;
    out->stopped      = g_ls_error != NULL;
    out->is_host      = (g_es_online && g_es_host_id == g_es_peer_id) ? 1 : 0;
    out->has_spectator = g_has_spectator;
    out->spectator = g_boot_role == BOOT_WATCH;
    out->waiting_peer = g_ls_waiting_peer;
    out->peer_id      = g_es_peer_id;
    out->room_id      = g_es_room_id;
    out->room_code    = g_es_room_code;
    out->tick         = g_ls_tick;
    out->ping_ms      = g_ping_ms;
    out->player_count = g_es_room_players;
    out->max_players  = g_es_room_max ? g_es_room_max : 2u;
    out->game_speed   = g_es_game_speed;
    out->match_mode   = g_es_match_mode;
    out->local_race   = g_es_local_race;
    out->local_ready  = g_es_local_ready;
    snprintf(out->server_host, sizeof(out->server_host), "%s", connected_host[0] ? connected_host : "AUTO LAN");
    snprintf(out->map_name, sizeof(out->map_name), "%s", g_es_map_name);
    memcpy(out->players, g_es_peers, sizeof(out->players));
}

void sc2_es_set_race(uint8_t race) {
    if (g_es_in_match || g_es_match_requested) return;
    g_es_local_race = (uint8_t)(race & 3u);
    save_ps4_lobby_prefs();
    if (g_es && g_es_online) es_set_race(g_es, (es_race_t)g_es_local_race);
}

void sc2_es_toggle_ready(void) {
    if (g_boot_role == BOOT_WATCH) return;
    if (g_es && g_es_online && g_es_room_id && !g_es_in_match && !g_es_match_requested)
        es_set_ready(g_es, !g_es_local_ready);
}

void sc2_es_update_settings(const char *map_name, uint8_t speed, uint8_t match_mode) {
    if (g_es_in_match || g_es_match_requested || (g_es_online && g_es_host_id != g_es_peer_id)) return;
    if (map_name && strlen(map_name) >= sizeof(g_es_map_name)) return;
    if (map_name && *map_name) snprintf(g_es_map_name, sizeof(g_es_map_name), "%s", map_name);
    g_es_game_speed = (uint8_t)(speed & 3u);
    g_es_match_mode = (uint8_t)(match_mode & 3u);
    save_ps4_lobby_prefs();
    if (g_es && g_es_online && g_es_host_id == g_es_peer_id) {
        es_update_settings(g_es, g_es_map_name, (es_game_speed_t)g_es_game_speed, (es_match_mode_t)g_es_match_mode);
    }
}

int sc2_es_launch_match(void) {
    if (!g_es || !g_es_online || !g_es_room_id) return -1;
    if (g_es_host_id != g_es_peer_id) return -2;
    if (g_es_match_mode == ES_MATCH_MELEE_1V1 && g_boot_role != BOOT_HOST) return -7;
    if (g_es_in_match || g_es_match_requested || g_ls_error) return -3;
    if (g_es_room_players != 2 || !g_es_peers[0].ready || !g_es_peers[1].ready) return -4;
    if ((g_es_match_mode == ES_MATCH_MELEE_1V1) != (strncmp(g_es_map_name, "Melee/", 6) == 0)) return -5;
    if (es_start_match(g_es) != 0) return -6;
    g_es_match_requested = 1;
    return 0;
}

int sc2_es_hud_banner(char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = '\0';
    if (g_ls_error) {
        if (playback) snprintf(out, cap, "%s  T%u", g_ls_error, g_ls_tick);
        else snprintf(out, cap, "ES STOP T%u: %s - DISCONNECT", g_ls_tick, g_ls_error);
        return 2;
    }
    return 0;
}

void sc2_es_status_line(char *out, size_t cap) {
    if (!out || !cap) return;
    if (g_ls_error) {
        snprintf(out, cap, "ES STOP T%u: %s", g_ls_tick, g_ls_error);
    } else if (playback) {
        snprintf(out, cap, "EUTHERSPHERE: REPLAY T%u", g_ls_tick);
    } else if (g_es_online && g_es_in_match) {
        snprintf(out, cap, "EUTHERSPHERE: SYNC T%u (%u/%u)",
                 g_ls_tick, g_es_room_players, g_es_room_max);
    } else if (g_es_online && g_es_room_id) {
        snprintf(out, cap, "EUTHERSPHERE LOBBY: CODE %u (%u/%u)",
                 g_es_room_code, g_es_room_players, g_es_room_max);
    } else if (g_es_online) {
        snprintf(out, cap, "EUTHERSPHERE LOBBY: ONLINE #%u", g_es_peer_id);
    } else {
        snprintf(out, cap, "EUTHERSPHERE MULTIPLAYER LOBBY");
    }
}

int sc2_es_is_online(void) {
    return g_es_online;
}

static uint8_t resolve_lobby_race(uint8_t raw_race, uint32_t salt) {
    if (raw_race <= 2u) return raw_race; /* 0=Terran, 1=Protoss, 2=Zerg */
    uint32_t seed = g_es_random_seed ? g_es_random_seed : 0x5C215405u;
    return (uint8_t)((seed ^ salt) % 3u);
}

void sc2_es_prepare_skirmish_launch(struct RecompCpu *cpu) {
    if (!cpu) return;
    int is_skirmish = (g_es_match_mode == ES_MATCH_MELEE_1V1) ||
                      (g_es_env_mode == (int)ES_MATCH_MELEE_1V1);
    if (!is_skirmish) return;

    uint32_t launch_cfg = mem_r32(cpu, 0x01932370u);
    if (launch_cfg < 0x10000u || launch_cfg + 0x420u > cpu->mem_size) return;

    uint8_t raw_p1 = (g_es_room_players >= 1u) ? g_es_peers[0].race : g_es_local_race;
    uint8_t raw_p2 = (g_es_room_players >= 2u) ? g_es_peers[1].race : ai_race;
    uint8_t r1 = resolve_lobby_race(raw_p1, 0x11111111u);
    uint8_t r2 = resolve_lobby_race(raw_p2, 0x9E3779B9u);

    /* Enable P1 race override (0x08) + P2 race override (0x10) in fn_00b17df0 */
    uint32_t flags = mem_r32(cpu, launch_cfg + 1024u);
    mem_w32(cpu, launch_cfg + 1024u, flags | 0x18u);
    mem_w8(cpu, launch_cfg + 1037u, r1);
    mem_w8(cpu, launch_cfg + 1044u, r2);
    if (ai_difficulty >= 0) mem_w8(cpu, launch_cfg + 1045u, ai_difficulty);
    /* Ensure Slot 1 (Player 2) is populated by fn_00b17df0 */
    if (mem_r32(cpu, launch_cfg + 1040u) < 1u) {
        mem_w32(cpu, launch_cfg + 1040u, 1u);
    }
    /* Apply lobby game speed (0=Normal->2, 1=Fast->3, 2=Faster->4) */
    uint32_t sc2_speed = (g_es_game_speed == 2u) ? 4u : (g_es_game_speed == 1u ? 3u : 2u);
    mem_w32(cpu, launch_cfg + 1032u, sc2_speed);

    static const char *const kRaces[3] = { "Terran", "Protoss", "Zerg" };
    if (g_boot_confirmed && g_boot_role) {
        char line[160];
        snprintf(line, sizeof(line), "[euthersphere] Map init slot=%u P1=%s P2=%s speed=%u fixedseed_arg=%u",
                 g_es_local_slot, kRaces[r1], kRaces[r2], sc2_speed, mem_r32(cpu, 0x0169a6d8u));
        es_log(line);
    }
    fprintf(stderr, "[euthersphere-skirmish] Injecting 1v1 Setup: P1=%s P2=%s speed=%u seed=0x%08x\n",
            kRaces[r1], kRaces[r2], sc2_speed, g_es_random_seed);
    fflush(stderr);
}

static void patch_slot_table(struct RecompCpu *cpu, uint32_t table_va, uint8_t local_slot) {
    if (table_va < 0x10000u || table_va + 2u * 0x34u > cpu->mem_size) return;
    /* The local human owns the camera. The other slot receives relay orders. */
    for (uint32_t i = 0; i < 2u; ++i) {
        uint32_t s = table_va + i * 0x34u;
        uint8_t old_ctrl = mem_r8(cpu, s + 0u);
        uint8_t old_team = mem_r8(cpu, s + 3u);
        uint8_t new_ctrl = (i == (uint32_t)local_slot) ? 2u : 3u;
        mem_w8(cpu, s + 0u, new_ctrl);      /* 2=HUMAN (local), 3=passive remote */
        mem_w8(cpu, s + 3u, (uint8_t)i);    /* team 0 vs team 1 */
        mem_w32(cpu, s + 12u, 0u);          /* uid=0 (CLocalNetSession local user) */
        fprintf(stderr, "[euthersphere-skirmish] Slot %u @ 0x%08x: ctrl %u->%u, team %u->%u (local_slot=%u)\n",
                i, s, old_ctrl, (unsigned)new_ctrl, old_team, i, (unsigned)local_slot);
    }
    fflush(stderr);
}

void sc2_es_finalize_skirmish_lobby(struct RecompCpu *cpu, uint32_t lobby_va) {
    if (!cpu || lobby_va < 0x10000u || (uint64_t)lobby_va + 0x1abcu > cpu->mem_size) return;
    int is_skirmish = (g_es_match_mode == ES_MATCH_MELEE_1V1) ||
                      (g_es_env_mode == (int)ES_MATCH_MELEE_1V1);
    if (!is_skirmish) return;

    /* Patch live CLobby slot table (lobby + 0x1778) AND the copy in launch_cfg + 0x1cb0 + 0x0c */
    patch_slot_table(cpu, lobby_va + 0x1778u, g_es_local_slot);
    uint32_t launch_cfg = mem_r32(cpu, 0x01932370u);
    if (launch_cfg >= 0x10000u && (uint64_t)launch_cfg + 0x2000u <= cpu->mem_size) {
        if (g_boot_confirmed && g_boot_role) {
            /* Base15405 copies the lobby seed at +0x1ab8 to launch_cfg+0x1ffc.
             * The fixedseed command line option itself is a boolean switch. */
            char line[160];
            snprintf(line, sizeof(line), "[euthersphere] Lobby seed=%08x saved=%08x shared=%08x",
                     mem_r32(cpu, lobby_va + 0x1ab8u), mem_r32(cpu, launch_cfg + 0x1ffcu), g_es_random_seed);
            es_log(line);
            mem_w32(cpu, lobby_va + 0x1ab8u, g_es_random_seed);
            mem_w32(cpu, launch_cfg + 0x1ffcu, g_es_random_seed);
        }
        patch_slot_table(cpu, launch_cfg + 0x1cb0u + 0x0cu, g_es_local_slot);
    }
}
