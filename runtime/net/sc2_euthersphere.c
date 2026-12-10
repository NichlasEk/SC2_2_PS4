/*
 * SC2_2_PS4 <-> EutherSphere Bridge (v0.1)
 *
 * Connects StarCraft II (PC & PS4) to an EutherSphere relay/lockstep server.
 * Configured via:
 *   - PS4: /data/sc2/euthersphere.txt  (line 1: host[:port], line 2: player name)
 *   - PC : EUTHERSPHERE_HOST=host[:port], EUTHERSPHERE_NAME=name
 */

#include "sc2_euthersphere.h"
#include "euthersphere.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static es_client_t *g_es = NULL;
static int          g_es_inited = 0;
static int          g_es_online = 0;
static int          g_es_auto_room = 0;
static uint32_t     g_es_peer_id = 0;
static uint32_t     g_es_room_id = 0;
static uint16_t     g_es_room_code = 0;
static uint8_t      g_es_room_players = 0;
static uint8_t      g_es_room_max = 0;
static uint8_t      g_es_in_match = 0;
static uint32_t     g_es_tick = 0;
static int          g_es_has_manual_host = 0;
static char         g_es_host[64] = "";
static uint16_t     g_es_port = (uint16_t)ES_DEFAULT_TCP_PORT;
static char         g_es_name[ES_MAX_NAME] =
#ifdef __PS4__
    "PS4_Commander";
#else
    "PC_Commander";
#endif

static void es_log(const char *msg) {
#ifdef __PS4__
    extern void ps4_trace(const char *msg);
    ps4_trace(msg);
#else
    fprintf(stderr, "%s\n", msg);
#endif
}

static void parse_host_port(const char *spec) {
    if (!spec || !*spec) return;
    char tmp[96];
    snprintf(tmp, sizeof(tmp), "%s", spec);
    /* trim newline/CR/spaces */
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

static void load_config(int *want_autoconnect) {
    *want_autoconnect = 0;
#ifdef __PS4__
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
#endif
}

static int connect_now(void) {
    if (!g_es) g_es = es_client_create();
    if (!g_es) return -1;

    /* If no manual Internet/LAN host was set, auto-discover on LAN (UDP :24802)! */
    if (!g_es_has_manual_host || !g_es_host[0]) {
        es_log("[euthersphere] Auto-scanning LAN for EutherSphere server (UDP :24802)...");
        es_server_info_t found[2];
        int n = es_discover_lan(found, 2, 0u, 300);
        if (n > 0) {
            snprintf(g_es_host, sizeof(g_es_host), "%s", found[0].host);
            g_es_port = found[0].tcp_port;
            char dbuf[160];
            snprintf(dbuf, sizeof(dbuf), "[euthersphere] Found '%s' at %s:%u!",
                     found[0].server_name, g_es_host, g_es_port);
            es_log(dbuf);
        } else {
            es_log("[euthersphere] No LAN server found (put host:port in /data/sc2/euthersphere.txt for Internet)");
            return -1;
        }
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
             g_es_host, g_es_port, g_es_name);
    es_log(buf);

    if (es_connect(g_es, g_es_host, g_es_port, g_es_name, "sc2-wol", plat) != 0) {
        es_log("[euthersphere] Connection failed (server unreachable)");
        return -1;
    }
    g_es_auto_room = 1;
    return 0;
}

void sc2_es_init(void) {
    if (g_es_inited) return;
    g_es_inited = 1;
    int autoconnect = 0;
    load_config(&autoconnect);
    if (autoconnect) connect_now();
}

int sc2_es_toggle_connect(void) {
    if (!g_es_inited) sc2_es_init();
    if (g_es && es_is_connected(g_es)) {
        es_disconnect(g_es);
        g_es_online = 0;
        g_es_peer_id = 0;
        g_es_room_id = 0;
        g_es_room_code = 0;
        g_es_room_players = 0;
        g_es_in_match = 0;
        es_log("[euthersphere] Disconnected");
        return 0;
    }
    int dummy = 0;
    load_config(&dummy);
    return connect_now() == 0 ? 1 : -1;
}

void sc2_es_pump(void) {
    if (!g_es_inited) sc2_es_init();
    if (!g_es || !es_is_connected(g_es)) return;

    es_event_t ev;
    int drained = 0;
    while (drained++ < 8) {
        int r = es_poll(g_es, &ev);
        if (r == 0) break;
        if (r < 0) {
            g_es_online = 0;
            g_es_room_id = 0;
            g_es_in_match = 0;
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
            if (g_es_auto_room) es_list_rooms(g_es);
            break;

        case ES_EVT_ROOM_LIST:
            if (g_es_auto_room && g_es_room_id == 0) {
                g_es_auto_room = 0;
                uint32_t target_room = 0;
                for (uint16_t i = 0; i < ev.u.room_list.count; ++i) {
                    const es_room_info_t *ri = &ev.u.room_list.rooms[i];
                    if (strcmp(ri->game_id, "sc2-wol") == 0 && !ri->in_match &&
                        ri->player_count < ri->max_players) {
                        target_room = ri->room_id;
                        break;
                    }
                }
                if (target_room) {
                    snprintf(msg, sizeof(msg), "[euthersphere] Joining open SC2 room #%u", target_room);
                    es_log(msg);
                    es_join_room(g_es, target_room, NULL);
                } else {
                    es_log("[euthersphere] Creating new SC2 room 'SC2 PS4-PC Lobby'");
                    es_create_room(g_es, "SC2 PS4-PC Lobby", "sc2-wol", "LostTemple.SC2Map",
                                   NULL, ES_MODE_LOCKSTEP, 2, 16);
                }
            }
            break;

        case ES_EVT_ROOM_STATE:
            g_es_room_id      = ev.u.room_state.room_id;
            g_es_room_code    = ev.u.room_state.room_code;
            g_es_room_players = ev.u.room_state.player_count;
            g_es_room_max     = ev.u.room_state.max_players;
            g_es_in_match     = ev.u.room_state.in_match;
            snprintf(msg, sizeof(msg), "[euthersphere] Room #%u [CODE %u] '%s' (%u/%u players)",
                     g_es_room_id, g_es_room_code, ev.u.room_state.room_name, g_es_room_players, g_es_room_max);
            es_log(msg);
            break;

        case ES_EVT_CHAT:
            snprintf(msg, sizeof(msg), "[euthersphere] CHAT <%s>: %s",
                     ev.u.chat.name, ev.u.chat.text);
            es_log(msg);
            break;

        case ES_EVT_MATCH_STARTED:
            g_es_in_match = 1;
            g_es_tick = 0;
            snprintf(msg, sizeof(msg), "[euthersphere] MATCH STARTED room=#%u seed=0x%08x",
                     ev.u.match_started.room_id, ev.u.match_started.random_seed);
            es_log(msg);
            break;

        case ES_EVT_LOCKSTEP_BUNDLE:
            g_es_tick = ev.u.bundle.tick + 1u;
            break;

        case ES_EVT_DESYNC:
            snprintf(msg, sizeof(msg), "[euthersphere] DESYNC at tick=%u (bad peer=#%u)",
                     ev.u.desync.tick, ev.u.desync.bad_peer_id);
            es_log(msg);
            break;

        case ES_EVT_ERROR:
            snprintf(msg, sizeof(msg), "[euthersphere] ERROR %u: %s",
                     ev.u.error.code, ev.u.error.message);
            es_log(msg);
            break;

        default:
            break;
        }
    }
}

void sc2_es_status_line(char *out, size_t cap) {
    if (!out || !cap) return;
    if (g_es_online && g_es_room_id) {
        snprintf(out, cap, "EUTHERSPHERE: ON  CODE %u (%u/%u)",
                 g_es_room_code, g_es_room_players, g_es_room_max);
    } else if (g_es_online) {
        snprintf(out, cap, "EUTHERSPHERE: ONLINE #%u (LOBBY)", g_es_peer_id);
    } else {
        snprintf(out, cap, "EUTHERSPHERE: LAN AUTO-SCAN (X)");
    }
}

int sc2_es_is_online(void) {
    return g_es_online;
}
