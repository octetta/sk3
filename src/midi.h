#ifndef SKRED_MIDI_H
#define SKRED_MIDI_H

#include <stdint.h>
#include "api.h"

/* Internal bridge from the MIDI callback into api.c's bounded event ring. */
void skred_control_midi_event(int type, int channel, int data1, int data2);
void skred_control_midi_event_ex(int type, int channel, int data1, int data2, int routed);

/* Runtime command router. Returns 0 when line is not a MIDI command. */
int skred_midi_command(const char *line);

/* Hardware-free test seam: applies the public event mask and publishes. */
void skred_midi_test_inject(int type, int channel, int data1, int data2);

int skred_midi_binding_set_ctr(int type, int channel, int data1,
    const char *command, int ctr_id, uint32_t ctr_gen);
int skred_midi_binding_remove_ctr(int type, int channel, int data1, int ctr_id);
void skred_midi_binding_free_ctr(int ctr_id);
/* Called only by the control dispatcher after it consumes a MIDI event. */
int skred_midi_route_event(const skred_control_event_t *event);

/* Execute expanded MIDI bindings in api.c's dedicated dispatcher context. */
int skred_control_midi_command(const char *command);
int skred_control_midi_command_ctr(const char *command, int ctr_id,
    uint32_t ctr_gen);

void skred_midi_debug_set(int on);
int  skred_midi_debug_get(void);

#endif
