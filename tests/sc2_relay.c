/* Two independent processes running the SC2 bridge, with synthetic orders. */
#include "../runtime/net/euthersphere.c"
#include "../runtime/net/sc2_euthersphere.c"
#include <assert.h>
#include <time.h>

/* Mock only guest functions. Exercise the real slot 22 -> relay -> slot 8 path. */
enum { LIST = 0x10000, MSG = 0x11000, GAME = 0x20000, STACK = 0x40000 };
static unsigned applied;

void recomp_call(RecompCpu *cpu, uint32_t target) {
    unsigned args = 1;
    switch (target) {
    case 0x00ed5680u: /* pop */
        mem_w32(cpu, mem_r32(cpu, cpu->esp + 4), MSG);
        mem_w32(cpu, LIST, 0);
        break;
    case 0x00bf2100u: args = 2; break;
    case 0x0132c780u: /* encode one byte */
        mem_w32(cpu, cpu->ecx + 12, 8);
        mem_w8(cpu, g_ls_guest_scratch + 0x40, (uint8_t)(g_ls_tick + g_es_local_slot));
        break;
    case 0x00bf20d0u: args = 0; break;
    case 0x0132cef0u: /* decode */
        assert(mem_r8(cpu, g_ls_guest_scratch + 0x440) == g_ls_tick - g_ls_lead + applied);
        mem_w32(cpu, cpu->edx, MSG);
        mem_w32(cpu, MSG + 20, 2);
        cpu->eax = 0;
        break;
    case 0x00a15ee0u:
        assert(g_es_match_mode == ES_MATCH_MELEE_1V1);
        assert(mem_r8(cpu, MSG + 25) == applied + 1);
        ++applied;
        break;
    case 0x00a16070u:
        assert(g_es_match_mode == ES_MATCH_COOP_MIRROR);
        ++applied;
        break;
    case 0x00ed5400u: args = 5; break;
    default: assert(0);
    }
    cpu->esp += 4 * (1 + args);
}

static void pump(void) {
    struct timespec delay = {0, 1000000};
    nanosleep(&delay, NULL);
    sc2_es_pump();
}

static int confirm_pair(const sc2_es_lobby_snapshot_t *state) {
    static int shown, confirmed;
    if (state->is_host && state->room_code && !shown && !state->local_ready) {
        printf("code %u\n", state->room_code);
        fflush(stdout);
        shown = 1;
    }
    if (state->ping_ms && state->player_count == 2 && !state->local_ready && !confirmed) {
        confirmed = 1;
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    int host = !strcmp(argv[1], "host");
    if (getenv("SC2_TEST_INVITE")) {
        sc2_es_selection_t sel = {.host = host, .invite = 1, .race = !host, .speed = 2,
            .code = atoi(getenv("SC2_TEST_INVITE")), .map = "Melee/Test.SC2Map"};
        int result = sc2_es_pair(getenv("SC2_TEST_ROOT"), &sel, confirm_pair);
        if (getenv("SC2_TEST_MISMATCH")) {
            assert(result < 0 && strstr(sc2_es_pair_error(), "DOES NOT MATCH"));
            puts("Mismatched map rejected");
            return 0;
        }
        assert(result == 1 && g_es_local_slot == !host && g_es_game_speed == 2);
        assert(g_es_peers[0].race == 0 && g_es_peers[1].race == 1);
    } else if (getenv("SC2_TEST_ROOT")) {
        assert(setenv("EUTHERSPHERE_ROLE", argv[1], 1) == 0);
        assert(sc2_es_boot_match(getenv("SC2_TEST_ROOT")) == 1);
        assert(g_boot_confirmed && g_es_in_match && g_es_local_slot == !host);
        assert(strstr(getenv("SC2_ARGS"), " -fixedseed "));
    } else {
        sc2_es_init();
        while (!g_es_room_id) pump();
        assert((g_es_peer_id == g_es_host_id) == host);
        if (host) {
            puts("room created");
            fflush(stdout);
            while (g_es_room_players != 2 || !g_es_peers[1].ready) pump();
            assert(sc2_es_launch_match() == 0);
        }
        while (!g_es_in_match) pump();
    }
    RecompCpu cpu = {.mem_size = 0x1800000};
    cpu.mem = calloc(1, cpu.mem_size);
    assert(cpu.mem);
    mem_w32(&cpu, 0x01777020u, GAME);
    g_es_hooked_ns = 0x50000;
    g_ls_guest_scratch = 0x60000;
    if (getenv("SC2_TEST_WINDOW")) g_ls_lead = ONLINE_LEAD;
    for (unsigned tick = 0; tick <= 200 + g_ls_lead; ++tick) {
        applied = 0;
        cpu.esp = STACK;
        cpu.ecx = g_es_hooked_ns;
        mem_w32(&cpu, STACK + 4, LIST);
        mem_w32(&cpu, LIST, 1);
        mem_w32(&cpu, MSG + 20, 2);
        sc2_es_netsession_dispatch(&cpu, 22);
        assert(!applied && cpu.esp == STACK + 8 && g_ls_tx_len == 3);
        if (!host && tick == 200) g_ls_digest ^= 8;
        do {
            cpu.esp = STACK;
            cpu.ecx = g_es_hooked_ns;
            sc2_es_netsession_dispatch(&cpu, 8);
            assert(cpu.esp == STACK + 24);
            if (g_ls_waiting_peer && !g_ls_error) pump();
        } while (!g_ls_error && g_ls_tick == tick);
        if (tick == 200 + g_ls_lead) {
            assert(g_ls_error && !strcmp(g_ls_error, "DESYNC"));
            break;
        }
        assert(!g_ls_error && g_ls_tick == tick + 1 && applied == (tick < g_ls_lead ? 0 : 2));
    }
    assert(!applied && g_ls_cmds_recv == 200);
    free(cpu.mem);
    printf("%s: 200 turns + deliberate desync OK\n", argv[1]);
    es_client_destroy(g_es);
}
