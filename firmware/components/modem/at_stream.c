#include "at_stream.h"
#include <string.h>

static bool starts_with(const char *line, const char *prefix)
{
    return strncmp(line, prefix, strlen(prefix)) == 0;
}

gw_sim_state_t gw_at_sim_state(const char *line)
{
    const char prefix[] = "+CPIN:";
    if (!starts_with(line, prefix))
        return GW_SIM_UNKNOWN;

    const char *state = line + sizeof(prefix) - 1;
    state += strspn(state, " \t");
    size_t length = strlen(state);
    while (length > 0 && (state[length - 1] == ' ' || state[length - 1] == '\t'))
        length--;

    if (length == 5 && memcmp(state, "READY", length) == 0) return GW_SIM_READY;
    if (length == 7 && memcmp(state, "SIM PIN", length) == 0) return GW_SIM_PIN_REQUIRED;
    if (length == 7 && memcmp(state, "SIM PUK", length) == 0) return GW_SIM_PUK_REQUIRED;
    return GW_SIM_UNKNOWN;
}

bool gw_at_cnum_number(const char *line, char *number, size_t size)
{
    if (!number || size < 2 || !starts_with(line, "+CNUM:"))
        return false;

    // The number is the last quoted field that only contains dial characters.
    // Some modems omit the alpha field, leaving the number as the first field.
    const char *best = NULL;
    size_t best_length = 0;
    for (const char *quote = line; (quote = strchr(quote, '"')) != NULL;) {
        const char *end = strchr(++quote, '"');
        if (!end)
            break;
        const size_t length = (size_t)(end - quote);
        bool valid = length > 0 && length < size;
        for (size_t i = 0; valid && i < length; i++) {
            const char c = quote[i];
            if (c != '+' && (c < '0' || c > '9'))
                valid = false;
        }
        if (valid) {
            best = quote;
            best_length = length;
        }
        quote = end + 1;
    }
    if (!best)
        return false;
    memcpy(number, best, best_length);
    number[best_length] = '\0';
    return true;
}

static bool is_hex_pdu(const char *line)
{
    const size_t len = strlen(line);
    return len >= 2 && len % 2 == 0 && strspn(line, "0123456789abcdefABCDEF") == len;
}

static gw_at_kind_t classify(gw_at_stream_t *s)
{
    const char *line = s->line;
    if (starts_with(line, "+CMTI:")) return GW_AT_STORED_NOTICE;
    if (starts_with(line, "+CMT:")) {
        s->next_pdu = GW_AT_DIRECT_PDU;
        return GW_AT_DIRECT_HEADER;
    }
    if (starts_with(line, "+CDS:")) {
        s->next_pdu = GW_AT_REPORT_PDU;
        return GW_AT_REPORT_HEADER;
    }
    if (strcmp(line, "OK") == 0) return GW_AT_OK;
    if (strcmp(line, "ERROR") == 0 || starts_with(line, "+CMS ERROR:") ||
        starts_with(line, "+CME ERROR:")) return GW_AT_ERROR;
    if (starts_with(line, "+CMGS:")) return GW_AT_REFERENCE;
    if (starts_with(line, "+MIPURC:") || starts_with(line, "+MIPOPEN:") ||
        starts_with(line, "+MIPCLOSE:") || starts_with(line, "+MNTP:"))
        return GW_AT_CELLULAR_URC;
    if (starts_with(line, "+MIPRD:") || starts_with(line, "+MIPSEND:"))
        return GW_AT_LINE;
    if (s->next_pdu != GW_AT_LINE) {
        const gw_at_kind_t expected = s->next_pdu;
        s->next_pdu = GW_AT_LINE;
        return is_hex_pdu(line) ? expected : GW_AT_INVALID_PDU;
    }
    return GW_AT_LINE;
}

void gw_at_feed(gw_at_stream_t *s, const uint8_t *bytes, size_t size,
                gw_at_listener_t listener, void *context)
{
    for (size_t i = 0; i < size; ++i) {
        const uint8_t ch = bytes[i];
        if (s->prompt_space) {
            s->prompt_space = false;
            if (ch == ' ') continue;
        }
        if (ch == '\r' || ch == '\n') {
            if (!s->discard_line && s->used != 0) {
                s->line[s->used] = '\0';
                listener(classify(s), s->line, context);
            }
            s->used = 0;
            s->discard_line = false;
            continue;
        }
        if (s->discard_line) continue;
        if (ch == '>' && s->used == 0) {
            listener(GW_AT_PROMPT, ">", context);
            s->prompt_space = true;
        } else if (ch == 0 || s->used == sizeof(s->line) - 1) {
            s->discard_line = true;
            s->next_pdu = GW_AT_LINE;
            listener(GW_AT_OVERFLOW, "", context);
        } else {
            s->line[s->used++] = (char)ch;
        }
    }
}
