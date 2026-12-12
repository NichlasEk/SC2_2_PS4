/* Host-side overlay check with a simulated network stop. */
#include "../hal/ps4_overlay.h"
#include <assert.h>

static int stopped;
int sc2_es_hud_banner(char *out, size_t cap) {
    snprintf(out, cap, "%s", stopped ? "ES STOP" : "");
    return stopped ? 2 : 0;
}
void sc2_es_status_line(char *out, size_t cap) { snprintf(out, cap, "OFFLINE"); }
void sc2_es_get_lobby(sc2_es_lobby_snapshot_t *s) { memset(s, 0, sizeof(*s)); }

static uint32_t pixels[640 * 360];
static int render(float fps) {
    return ovl_render_rgba(pixels, 640, 360, fps, 20.0f);
}
int main(void) {
    pixels[0] = 123;
    assert(!g_ovl_fps_hud && render(50) == 0 && pixels[0] == 123);
    g_ovl_fps_hud = 1;
    assert(render(50) == 2 && pixels[0] == 0);
    assert(render(50) == 1 && render(51) == 2);
    g_ovl_fps_hud = 0;
    assert(render(51) == 0);
    stopped = 1;
    assert(render(51) == 2 && pixels[28 * 640 + 118] != 0);
    stopped = 0;
    assert(render(51) == 0);
    g_sc2_maps[0] = g_sc2_builtin_maps[0];
    g_ovl_open = 1;
    assert(render(51) == 2);
    puts("Hidden HUD, optional FPS, redraw cache, stop warning and menu OK");
}
