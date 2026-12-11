/* Two independent processes running the SC2 bridge, with synthetic orders. */
#include "../runtime/net/euthersphere.c"
#include "../runtime/net/sc2_euthersphere.c"
#include <assert.h>
#include <time.h>

static void pump(void) {
    struct timespec delay = {0, 1000000};
    nanosleep(&delay, NULL);
    sc2_es_pump();
}

int main(int argc, char **argv) {
    assert(argc == 2);
    int host = !strcmp(argv[1], "host");
    sc2_es_init();
    while (!g_es_room_id) pump();
    assert((g_es_peer_id == g_es_host_id) == host);
    if (host) {
        puts("room created");
        fflush(stdout);
        while (g_es_room_players != 2 || !g_es_peers[1].ready) pump();
        assert(sc2_es_launch_match() == 0);
    } else {
        if (!g_es_local_ready) sc2_es_toggle_ready();
    }
    while (!g_es_in_match) pump();
    for (unsigned tick = 0; tick <= 200; ++tick) {
        g_ls_tx_len = 3;
        es_put_u16(g_ls_tx_buf, 1);
        g_ls_tx_buf[2] = (uint8_t)(tick + g_es_local_slot);
        if (!host && tick == 200) g_ls_digest ^= 8;
        flush_local_turn_to_server();
        while (!g_ls_error && g_ls_pending.type == ES_EVT_NONE) pump();
        if (tick == 200) {
            assert(g_ls_error && !strcmp(g_ls_error, "DESYNC"));
            break;
        }
        assert(!g_ls_error && g_ls_pending.u.bundle.tick == tick);
        for (unsigned i = 0; i < 2; ++i)
            assert(g_ls_pending.u.bundle.entries[i].cmd[2] == tick + i);
        g_ls_digest = ls_next_digest(g_ls_digest, &g_ls_pending);
        g_ls_pending.type = ES_EVT_NONE;
        ++g_ls_tick;
        g_ls_turn_sent = 0;
    }
    printf("%s: 200 turns + deliberate desync OK\n", argv[1]);
    es_client_destroy(g_es);
}
