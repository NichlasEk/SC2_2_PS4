#ifndef SC2_EUTHERSPHERE_H
#define SC2_EUTHERSPHERE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize EutherSphere bridge (auto-connects if EUTHERSPHERE_HOST is set on PC
 * or /data/sc2/euthersphere.txt has "autoconnect=1" on PS4). */
void sc2_es_init(void);

/* Non-blocking per-frame pump called from SC2's EventDispatcher::Pump (0x00bc3130).
 * Zero overhead when disconnected. */
void sc2_es_pump(void);

/* Toggle connection from PS4 L3+R3 overlay (Connect <-> Disconnect).
 * When connected, automatically lists rooms and joins/creates an sc2-wol room. */
int  sc2_es_toggle_connect(void);

/* Format short uppercase status for the PS4 overlay menu. */
void sc2_es_status_line(char *out, size_t cap);

/* Returns 1 if connected to an EutherSphere server. */
int  sc2_es_is_online(void);

#ifdef __cplusplus
}
#endif

#endif /* SC2_EUTHERSPHERE_H */
