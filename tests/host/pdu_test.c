#include "pdu.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x)                                                                                        \
    do {                                                                                                \
        if (!(x)) {                                                                                     \
            fprintf(stderr, "failed line %d\n", __LINE__);                                              \
            return 1;                                                                                   \
        }                                                                                               \
    } while (0)
int main(void)
{
    gw_pdus_t out;
    gw_deliver_t msg;
    char phone[18], body[800];
    CHECK(gw_phone("13800001001", phone) && !strcmp(phone, "+8613800001001"));
    CHECK(!gw_phone("123abc", phone));
    CHECK(!gw_encode("+12025550123", "hello", 1, &out) && out.count == 1 && out.gsm);
    CHECK(!strcmp(out.hex[0], "0021000B912120550521F3000005E8329BFD06"));
    CHECK(out.tpdu[0] == strlen(out.hex[0]) / 2 - 1);
    for (int i = 0; i < 71; i++)
        memcpy(body + 3 * i, "\xe4\xb8\xad", 3);
    body[210] = 0;
    CHECK(!gw_encode(phone, body, 7, &out) && out.count == 1);
    memcpy(body + 210, "\xe4\xb8\xad", 4);
    CHECK(!gw_encode(phone, body, 7, &out) && out.count == 2 && !out.gsm &&
          strstr(out.hex[0], "050003070201"));
    memset(body, 'a', 152);
    memset(body + 152, '^', 5);
    body[157] = 0;
    CHECK(!gw_encode(phone, body, 9, &out) && out.count == 2 && out.gsm);
    CHECK(!strncmp(out.hex[0], "0061", 4));
    CHECK(!strcmp(gw_encode(phone, "\xf0\x9f\x98\x80", 1, &out), "UNSUPPORTED_CHARACTER"));
    CHECK(!strcmp(gw_encode(phone, "\xe0\x80\x80", 1, &out), "UNSUPPORTED_CHARACTER"));
    CHECK(gw_decode("00000B912120550521F300006211031200000005E8329BFD06", &msg));
    CHECK(!strcmp(msg.sender, "+12025550123") && !strcmp(msg.text, "hello"));
    CHECK(gw_decode("00400B912120550521F300086211031200000009060804123402014E2D", &msg));
    CHECK(msg.ref == 0x1234 && msg.ref_bits == 16 && msg.total == 2 && msg.part == 1 &&
          !strcmp(msg.text, "\xe4\xb8\xad"));
    CHECK(!gw_decode("00400B912120550521F300086211031200000008060804123402014E2D", &msg));
    CHECK(gw_decode("00000B912120550521F300004230100050002305E8329BFD06", &msg));
    CHECK(!strcmp(msg.carrier_at, "2024-02-29T16:05:00Z"));
    CHECK(gw_decode("00000B912120550521F300005221133205000A05E8329BFD06", &msg));
    CHECK(!strcmp(msg.carrier_at, "2026-01-01T04:50:00Z"));
    CHECK(gw_decode("00000B912120550521F300004220030050002305E8329BFD06", &msg));
    CHECK(!*msg.carrier_at && !strcmp(msg.text, "hello")); // February 30, body still usable.
    CHECK(!gw_decode("FFFFFFFF", &msg));
    gw_status_t report;
    CHECK(gw_status_decode("00062A0B912120550521F3621103120000006211401200000000", &report));
    CHECK(report.mr == 42 && report.status == 0 && !strcmp(report.delivered_at, "2026-11-04T21:00:00Z"));
    CHECK(gw_status_decode("00062A0B912120550521F3621103120000006211031200000001", &report));
    CHECK(report.status == 1);
    CHECK(!gw_status_decode("FFFFFFFF", &report));
    return 0;
}
