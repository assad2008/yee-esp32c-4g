#include "receive_mode.h"

const char *gw_probe_rx_mode(const gw_rx_probe_t *probe)
{
    bool can_read = probe->read_test();
    bool sm = *probe->synchronized && probe->scan_bank("SM", can_read);
    bool me = *probe->synchronized && probe->scan_bank("ME", can_read);
    if (!*probe->synchronized) return "rx_unverified";
    if (sm || me) {
        probe->stored_notice();
        return *probe->synchronized ? "stored" : "rx_unverified";
    }
    return probe->verify_direct() ? "direct" : "rx_unverified";
}
