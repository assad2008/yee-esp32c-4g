#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { GW_PART_PENDING, GW_PART_ARMED, GW_PART_SUBMITTED,
               GW_PART_REJECTED, GW_PART_UNKNOWN } gw_part_state_t;

typedef enum { GW_MODEM_ACCEPTED, GW_MODEM_DEFINITE_REJECTION, GW_MODEM_UNCERTAIN } gw_submit_result_t;

typedef struct {
    void *context;
    // Enter CMGS prompt and write the hex PDU, never the terminating Ctrl-Z.
    bool (*stage_pdu)(void *, const char *pdu_hex, size_t tpdu_bytes);
    void (*abort_and_resync)(void *);
    // Success means the state change is durably committed.
    bool (*persist)(void *, gw_part_state_t state, int reference);
    // Send Ctrl-Z exactly once and await a final result. Keep a partial MR if seen.
    gw_submit_result_t (*commit_once)(void *, int *reference);
} gw_send_ports_t;

// The outbox single writer must own this job and validate quota, SIM and deadline.
gw_part_state_t gw_send_part(gw_part_state_t saved, const char *pdu_hex, size_t tpdu_bytes,
                             const gw_send_ports_t *ports);
gw_part_state_t gw_recover_part(gw_part_state_t saved);
