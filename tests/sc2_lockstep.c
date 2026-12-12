/* Run from repo root with sh tests/sc2_lockstep.sh */
#include "../runtime/net/euthersphere.c"
#include "../runtime/net/sc2_euthersphere.c"
#include <assert.h>

int main(void) {
    int pair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
    es_client_t client = {.fd = pair[0], .connected = 1};
    g_es = &client;
    g_es_in_match = 1;
    g_es_online = 1;
    char banner[96] = "stale";
    assert(sc2_es_hud_banner(banner, sizeof(banner)) == 0 && !banner[0]);
    g_ls_waiting_peer = 1;
    assert(sc2_es_hud_banner(banner, sizeof(banner)) == 0 && !banner[0]);
    g_ls_waiting_peer = 0;
    g_es_ids[0] = 4;
    g_es_ids[1] = 9;
    uint8_t frame[ES_HEADER_SIZE + 32] = {0};
    es_write_header(frame, ES_MSG_LOCKSTEP_BUNDLE, 32);
    uint8_t *p = frame + ES_HEADER_SIZE;
    es_put_u16(p + 4, 2);
    es_put_u32(p + 12, 4);
    p[20] = 1;
    es_put_u32(p + 24, 9);
    es_event_t ev;
    assert(write(pair[1], frame, 15) == 15);
    assert(es_poll(g_es, &ev) == 0);
    assert(write(pair[1], frame + 15, sizeof(frame)-15) == sizeof(frame)-15);
    assert(es_poll(g_es, &ev) == 1 && ev.type == ES_EVT_LOCKSTEP_BUNDLE);
    flush_local_turn_to_server();
    assert(g_ls_turn_sent);
    ls_receive(&ev);
    ls_receive(&ev);
    assert(g_ls_pending.type == ES_EVT_LOCKSTEP_BUNDLE && !g_ls_error);
    g_ls_pending.type = ES_EVT_NONE;
    g_ls_tick = 1;
    ls_receive(&ev);
    assert(!g_ls_error && g_ls_pending.type == ES_EVT_NONE);
    ev.u.bundle.tick = 2;
    ls_receive(&ev);
    assert(g_ls_error);
    ls_reset_session();
    g_ls_turn_sent = 1;
    ev.u.bundle.tick = 0;
    ev.u.bundle.entries[1].cmd_len = 1;
    ls_receive(&ev);
    assert(g_ls_error && g_ls_pending.type == ES_EVT_NONE);
    es_put_u16(p + 22, 1);
    assert(write(pair[1], frame, sizeof(frame)) == sizeof(frame));
    assert(es_poll(g_es, &ev) == 1 && ev.type == ES_EVT_ERROR);
    ls_reset_session();
    close(pair[1]);
    g_ls_tx_len = 3;
    flush_local_turn_to_server();
    assert(g_ls_error && !g_ls_turn_sent && g_ls_tx_len == 3);
    ls_reset_session();
    uint32_t h = ls_initial_digest();
    g_es_local_slot = 1;
    assert(h && h == ls_initial_digest());
    g_es_peers[1].race = 2;
    assert(h != ls_initial_digest());
    ev = (es_event_t){.type = ES_EVT_LOCKSTEP_BUNDLE};
    ev.u.bundle.entries[0].cmd_len = 3;
    ev.u.bundle.entries[0].cmd[0] = 1;
    uint32_t next = ls_next_digest(h, &ev);
    ev.u.bundle.entries[0].cmd[2] = 1;
    assert(next != ls_next_digest(h, &ev));
    g_ls_turn_sent = 1;
    ev.u.bundle.flags = ES_BUNDLE_FLAG_DESYNC;
    ls_receive(&ev);
    assert(g_ls_error && g_ls_pending.type == ES_EVT_NONE);
    g_ls_waiting_peer = 1;
    assert(sc2_es_hud_banner(banner, sizeof(banner)) == 2 && strstr(banner, "DESYNC"));
    puts("SC2 lockstep OK");
}
