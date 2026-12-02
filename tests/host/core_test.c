#include "at_stream.h"
#include "cellular_at.h"
#include "receive_mode.h"
#include "storage_capacity.h"
#include "journal_frame.h"
#include "send_part.h"
#include "sync_receipt.h"
#include <string.h>

#define CHECK(expression) do { if (!(expression)) return __LINE__; } while (0)

typedef struct { gw_at_kind_t events[16]; unsigned count; } trace_t;
static void collect(gw_at_kind_t kind, const char *line, void *context)
{
    (void)line;
    trace_t *t = context;
    if (t->count < 16) t->events[t->count++] = kind;
}

typedef struct {
    bool arm_ok, finish_ok;
    gw_submit_result_t outcome;
    unsigned commits, aborts, writes;
    gw_part_state_t last;
} fake_sender_t;
static bool stage(void *ctx, const char *pdu, size_t len)
{
    (void)ctx;
    return len != 0 && *pdu != 0;
}
static void cancel(void *ctx) { ((fake_sender_t *)ctx)->aborts++; }
static bool persist(void *ctx, gw_part_state_t state, int reference)
{
    fake_sender_t *s = ctx;
    s->writes++;
    if (state == GW_PART_ARMED ? !s->arm_ok : !s->finish_ok) return false;
    if (state == GW_PART_SUBMITTED && reference != 7) return false;
    s->last = state;
    return true;
}
static gw_submit_result_t commit(void *ctx, int *reference)
{
    fake_sender_t *s = ctx;
    s->commits++;
    *reference = 7;
    return s->outcome;
}

int gw_core_checks(void)
{
    const char stream[] = "\r\n> \r\n+CMTI: \"SM\",1\r\n+CMGS: 7\r\nOK\r\n+CMT: ,2\r\nA1B2\r\n";
    gw_at_kind_t expected[] = {GW_AT_PROMPT, GW_AT_STORED_NOTICE, GW_AT_REFERENCE, GW_AT_OK,
                               GW_AT_DIRECT_HEADER, GW_AT_DIRECT_PDU};
    for (size_t chunk = 1; chunk <= sizeof(stream); ++chunk) {
        trace_t trace = {0}; gw_at_stream_t parser = {0};
        const size_t size = sizeof(stream) - 1;
        for (size_t pos = 0; pos < size; pos += chunk) {
            size_t n = size - pos < chunk ? size - pos : chunk;
            gw_at_feed(&parser, (const uint8_t *)stream + pos, n, collect, &trace);
        }
        CHECK(trace.count == 6 && memcmp(trace.events, expected, sizeof(expected)) == 0);
    }
    trace_t t = {0}; gw_at_stream_t parser = {0}; uint8_t long_line[520];
    memset(long_line, 'A', sizeof(long_line));
    gw_at_feed(&parser, long_line, sizeof(long_line), collect, &t);
    gw_at_feed(&parser, (const uint8_t *)"\r\nOK\r\n", 6, collect, &t);
    CHECK(t.count == 2 && t.events[0] == GW_AT_OVERFLOW && t.events[1] == GW_AT_OK);
    const char reports[] = "+CDS: 2\r\nABCD\r\n+CMT: ,2\r\nnot-hex\r\n";
    t = (trace_t){0};
    gw_at_feed(&parser, (const uint8_t *)reports, sizeof(reports) - 1, collect, &t);
    CHECK(t.count == 4 && t.events[0] == GW_AT_REPORT_HEADER && t.events[1] == GW_AT_REPORT_PDU);
    CHECK(t.events[2] == GW_AT_DIRECT_HEADER && t.events[3] == GW_AT_INVALID_PDU);
    const char cellular_lines[] = "+CMT: ,2\r\n+MIPURC: \"rtcp\",0,8,8\r\n+MIPRD: 0,0,2,0123\r\nA1B2\r\nOK\r\n";
    const gw_at_kind_t cellular_events[] = {GW_AT_DIRECT_HEADER, GW_AT_CELLULAR_URC, GW_AT_LINE,
                                            GW_AT_DIRECT_PDU, GW_AT_OK};
    t = (trace_t){0};
    gw_at_feed(&parser, (const uint8_t *)cellular_lines, sizeof(cellular_lines) - 1, collect, &t);
    CHECK(t.count == 5 && memcmp(t.events, cellular_events, sizeof(cellular_events)) == 0);

    CHECK(gw_at_sim_state("+CPIN: READY") == GW_SIM_READY);
    CHECK(gw_at_sim_state("+CPIN:\tREADY \t") == GW_SIM_READY);
    CHECK(gw_at_sim_state("+CPIN: SIM PIN") == GW_SIM_PIN_REQUIRED);
    CHECK(gw_at_sim_state("+CPIN: SIM PUK") == GW_SIM_PUK_REQUIRED);
    CHECK(gw_at_sim_state("+CPIN: SIM PIN2") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: SIM PUK2") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: NOT READY") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: ") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CME ERROR: 10") == GW_SIM_UNKNOWN);

    CHECK(gw_at_sim_state("+CPIN: READY") == GW_SIM_READY);
    CHECK(gw_at_sim_state("+CPIN:\tREADY \t") == GW_SIM_READY);
    CHECK(gw_at_sim_state("+CPIN: SIM PIN") == GW_SIM_PIN_REQUIRED);
    CHECK(gw_at_sim_state("+CPIN: SIM PUK") == GW_SIM_PUK_REQUIRED);
    CHECK(gw_at_sim_state("+CPIN: SIM PIN2") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: SIM PUK2") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: NOT READY") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CPIN: ") == GW_SIM_UNKNOWN);
    CHECK(gw_at_sim_state("+CME ERROR: 10") == GW_SIM_UNKNOWN);

    char number[32];
    CHECK(gw_at_cnum_number("+CNUM: \"Work\",\"+8613800138000\",145", number, sizeof(number)));
    CHECK(strcmp(number, "+8613800138000") == 0);
    CHECK(gw_at_cnum_number("+CNUM: ,\"13800138000\",129", number, sizeof(number)));
    CHECK(strcmp(number, "13800138000") == 0);
    CHECK(!gw_at_cnum_number("+CNUM: \"Work\",\"\",145", number, sizeof(number)));
    CHECK(!gw_at_cnum_number("+CNUM: \"Work\",\"+8613800138000\",145", number, 8));
    CHECK(!gw_at_cnum_number("+CPIN: READY", number, sizeof(number)));

    fake_sender_t s = {.arm_ok = true, .finish_ok = true, .outcome = GW_MODEM_ACCEPTED};
    gw_send_ports_t ports = {&s, stage, cancel, persist, commit};
    CHECK(gw_send_part(GW_PART_PENDING, "0000", 1, &ports) == GW_PART_SUBMITTED);
    CHECK(s.commits == 1 && s.writes == 2 && s.last == GW_PART_SUBMITTED);
    CHECK(gw_send_part(GW_PART_SUBMITTED, "0000", 1, &ports) == GW_PART_SUBMITTED && s.commits == 1);
    CHECK(gw_send_part(GW_PART_ARMED, "0000", 1, &ports) == GW_PART_UNKNOWN && s.commits == 1);
    s = (fake_sender_t){.arm_ok = false};
    CHECK(gw_send_part(GW_PART_PENDING, "0000", 1, &ports) == GW_PART_PENDING && s.commits == 0 && s.aborts == 1);
    s = (fake_sender_t){.arm_ok = true, .finish_ok = true, .outcome = GW_MODEM_UNCERTAIN};
    CHECK(gw_send_part(GW_PART_PENDING, "0000", 1, &ports) == GW_PART_UNKNOWN && s.commits == 1);
    s = (fake_sender_t){.arm_ok = true, .finish_ok = false, .outcome = GW_MODEM_ACCEPTED};
    CHECK(gw_send_part(GW_PART_PENDING, "0000", 1, &ports) == GW_PART_UNKNOWN && s.last == GW_PART_ARMED);

    uint8_t buf[32];
    gw_record_t entry = {2, 513, (const uint8_t *)"abc", 3}, got;
    size_t length = gw_frame_encode(buf, sizeof(buf), &entry), used;
    CHECK(length == GW_RECORD_OVERHEAD + 3);
    for (size_t n = 0; n < length; ++n) {
        CHECK(gw_frame_decode(buf, n, &got, &used) == GW_FRAME_TRUNCATED && used == 0);
    }
    CHECK(gw_frame_decode(buf, length, &got, &used) == GW_FRAME_OK && used == length);
    CHECK(got.seq == 513 && got.kind == 2 && got.length == 3 && memcmp(got.payload, "abc", 3) == 0);
    buf[12] ^= 1;
    CHECK(gw_frame_decode(buf, length, &got, &used) == GW_FRAME_CORRUPT && used == 0);

    CHECK(gw_retry_after("120", 0) == 120);
    CHECK(gw_retry_after("Thu, 01 Jan 1970 00:05:00 GMT", 100) == 200);
    CHECK(gw_retry_after("Tue, 01 Jan 2030 00:00:00 GMT", 1893455990) == 10);
    CHECK(gw_retry_after("Sat, 31 Feb 2024 01:00:00 GMT", 100) == 0);
    CHECK(gw_retry_after("-1", 100) == 0);
    CHECK(!strcmp(gw_sync_http_error(429, ""), "rate_limited"));
    CHECK(!strcmp(gw_sync_http_error(403, "DEVICE_MISMATCH"), "device_mismatch"));
    CHECK(!strcmp(gw_sync_http_error(409, "CONTENT_CONFLICT"), "content_conflict"));
    gw_content_ref_t current = {"00000000000000000000000000000001", 2,
        "4e09bc39d39870ff3520e6d979ae0c551efdbf2507bf9b57d2e8ba235c396170"};
    gw_content_ref_t old = current; old.version = 1;
    CHECK(!gw_sync_accept_stored(&current, &old));
    CHECK(gw_sync_accept_stored(&current, &current));
    old = current; old.message_id = "00000000000000000000000000000002";
    CHECK(!gw_sync_accept_stored(&current, &old));
    return 0;
}

static bool synced, sm_readable, me_readable, direct_readable, lose_sync;
static bool read_test_ok(void) { return true; }
static bool scan(const char *bank, bool capability)
{
    return capability && (!strcmp(bank, "SM") ? sm_readable : me_readable);
}
static bool notice(void) { if (lose_sync) synced = false; return false; }
static bool direct(void) { return direct_readable; }

int main(void)
{
    int result = gw_core_checks();
    if (result) return result;
    unsigned char bytes[4] = {0};
    CHECK(gw_cellular_decode_read("", bytes, sizeof(bytes)) == 0);
    CHECK(gw_cellular_decode_read("+MIPRD: 0,8,4,000daF22", bytes, sizeof(bytes)) == 4);
    CHECK(bytes[0] == 0 && bytes[1] == 13 && bytes[2] == 175 && bytes[3] == 34);
    CHECK(gw_cellular_decode_read("+MIPRD: 0,0,2,\"0aBb\"", bytes, sizeof(bytes)) == 2);
    CHECK(gw_cellular_decode_read("+MIPRD: 0,0,2,012", bytes, sizeof(bytes)) == -1);
    CHECK(gw_cellular_decode_read("+MIPRD: 0,0,2,0001", bytes, 1) == -1);
    CHECK(gw_cellular_parse_ntp("+MNTP: 0,\"24/02/29,00:30:00+32\"") == 1709137800);
    CHECK(gw_cellular_parse_ntp("+MNTP: 0,24/01/01,00:00:00-04") == 1704070800);
    CHECK(gw_cellular_parse_ntp("+MNTP: 0,25/02/29,00:00:00+00") == 0);
    CHECK(gw_cellular_parse_ntp("+MNTP: 2") == 0);
    size_t reserve = GW_RECORD_MAX_PAYLOAD + GW_RECORD_OVERHEAD;
    CHECK(!incoming_space_issue(true, reserve, GW_RECORD_SLOTS - 1,
                                GW_INBOX_BUDGET - reserve, GW_FRAGMENT_BUDGET - reserve));
    CHECK(!strcmp(incoming_space_issue(false, reserve, 0, 0, 0), "storage_unavailable"));
    CHECK(!strcmp(incoming_space_issue(true, reserve - 1, 0, 0, 0), "filesystem_low"));
    CHECK(!strcmp(incoming_space_issue(true, reserve, GW_RECORD_SLOTS, 0, 0), "index_full"));
    CHECK(!strcmp(incoming_space_issue(true, reserve, 0, GW_INBOX_BUDGET, 0), "inbox_low"));
    CHECK(!strcmp(incoming_space_issue(true, reserve, 0, 0, GW_FRAGMENT_BUDGET), "fragment_low"));
    const gw_rx_probe_t probe = {&synced, read_test_ok, scan, notice, direct};
    synced = true;
    CHECK(!strcmp(gw_probe_rx_mode(&probe), "rx_unverified"));
    direct_readable = true;
    CHECK(!strcmp(gw_probe_rx_mode(&probe), "direct"));
    me_readable = true;
    CHECK(!strcmp(gw_probe_rx_mode(&probe), "stored")); // Listing works, notifications unavailable.
    lose_sync = true;
    CHECK(!strcmp(gw_probe_rx_mode(&probe), "rx_unverified"));
    return 0;
}
