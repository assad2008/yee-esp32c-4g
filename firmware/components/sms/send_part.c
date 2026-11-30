#include "send_part.h"

gw_part_state_t gw_recover_part(gw_part_state_t saved)
{
    return saved == GW_PART_ARMED ? GW_PART_UNKNOWN : saved;
}

gw_part_state_t gw_send_part(gw_part_state_t saved, const char *pdu, size_t bytes,
                             const gw_send_ports_t *p)
{
    if (saved != GW_PART_PENDING) return gw_recover_part(saved);
    if (!p || !p->stage_pdu || !p->abort_and_resync || !p->persist || !p->commit_once ||
        !pdu || !*pdu || !bytes) return GW_PART_PENDING;

    if (!p->stage_pdu(p->context, pdu, bytes) ||
        !p->persist(p->context, GW_PART_ARMED, -1)) {
        p->abort_and_resync(p->context);
        return GW_PART_PENDING;
    }
    int reference = -1;
    const gw_submit_result_t result = p->commit_once(p->context, &reference);
    gw_part_state_t final = GW_PART_UNKNOWN;
    if (result == GW_MODEM_ACCEPTED && reference >= 0 && reference <= 255) final = GW_PART_SUBMITTED;
    if (result == GW_MODEM_DEFINITE_REJECTION && reference < 0) final = GW_PART_REJECTED;
    if (final == GW_PART_UNKNOWN) p->abort_and_resync(p->context);
    return p->persist(p->context, final, reference) ? final : GW_PART_UNKNOWN;
}
