#include "modem_probe.h"
#include "at_stream.h"
#include "cellular_at.h"
#include "receive_mode.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mailbox.h"
#include "runtime_status.h"
#include "send_part.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
    char bank[3];
    int index;
} slot_t;
static const gw_board_profile_t *hw;
static gw_at_stream_t stream;
static QueueHandle_t uart_events;
static TaskHandle_t modem_handle, store_handle;
static QueueHandle_t cellular_queue;
static SemaphoreHandle_t cellular_done;
static bool cellular_registered, cellular_open, cellular_disconnected;
static int cellular_open_result = -1;
static char cellular_time_line[40];
static slot_t slots[32];
static unsigned nslots;
static int first_listed;
static char directs[4][512];
static unsigned ndirect, lost, direct_lost;
static struct { slot_t slot; const char *reason; } blocked[32];
static int nblocked;
static char blocked_card[32];
static void slot_result(slot_t slot, const char *reason)
{
    records_lock();
    int i = 0;
    while (i < nblocked && (blocked[i].slot.index != slot.index ||
                            strcmp(blocked[i].slot.bank, slot.bank))) i++;
    if (reason && i < 32) {
        if (i == nblocked) nblocked++;
        blocked[i].slot = slot;
        blocked[i].reason = reason;
    } else if (!reason && i < nblocked) {
        blocked[i] = blocked[--nblocked];
    }
    records_unlock();
}
static char bank[3] = "SM", listed_bank[3], seen_card[32], model[64], revision[64];
static char cell_operator[32];
static char cell_number[32];
static int cell_act = -1, cell_reg_state = -1, cell_attached = -1;
static bool identified, scan_complete;
static uint8_t seen_slots[128];
void gw_modem_identity(cJSON *out)
{
    records_lock();
    setnum(out, "rx_blocked_slots", nblocked);
    setnum(out, "rx_direct_lost", __atomic_load_n(&direct_lost, __ATOMIC_RELAXED));
    if (nblocked) {
        setstr(out, "rx_slot_error", blocked[0].reason);
        if (!strcmp(strval(out, "rx_reason"), "ready")) setstr(out, "rx_reason", "slot_pending");
        setflag(out, "sms_rx_ready", false);
    }
    setstr(out, "model", model);
    setstr(out, "revision", revision);
    setstr(out, "cell_operator", cell_operator);
    setstr(out, "cell_number", cell_number);
    setnum(out, "cell_act", cell_act);
    setnum(out, "cell_reg", cell_reg_state);
    setnum(out, "cell_attached", cell_attached);
    if (modem_handle)
        setnum(out, "modem_stack_free", uxTaskGetStackHighWaterMark(modem_handle));
    if (store_handle)
        setnum(out, "sms_store_stack_free", uxTaskGetStackHighWaterMark(store_handle));
    records_unlock();
}
static bool synchronized, ready;
static int64_t next_poll;
static unsigned requested;
void gw_modem_refresh(void) { __atomic_store_n(&requested, 1, __ATOMIC_RELAXED); }
unsigned gw_modem_rx_errors(void) { return __atomic_load_n(&lost, __ATOMIC_RELAXED); }
static void direct_loss(unsigned count)
{
    __atomic_fetch_add(&direct_lost, count, __ATOMIC_RELAXED);
    __atomic_fetch_add(&lost, count, __ATOMIC_RELAXED);
}
static void rx_error(void) { __atomic_fetch_add(&lost, 1, __ATOMIC_RELAXED); }
typedef struct {
    const char *prefix;
    char line[512], pdu[512], error[64];
    bool ok, prompt, failed, read_pdu;
    int mr;
} result_t;
static result_t result;
static void push_slot(const char *b, int i)
{
    if ((strcmp(b, "SM") && strcmp(b, "ME")) || i < 0)
        return;
    for (unsigned j = 0; j < nslots; j++)
        if (slots[j].index == i && !strcmp(slots[j].bank, b))
            return;
    if (nslots < 32) {
        strcpy(slots[nslots].bank, b);
        slots[nslots++].index = i;
    }
}
static void on_line(gw_at_kind_t k, const char *line, void *unused)
{
    char b[3];
    int index;
    switch (k) {
    case GW_AT_STORED_NOTICE:
        if (sscanf(line, "+CMTI: \"%2[A-Z]\",%d", b, &index) == 2)
            push_slot(b, index);
        break;
    case GW_AT_DIRECT_PDU:
        if (ndirect < 4)
            strcpy(directs[ndirect++], line);
        else
            direct_loss(1);
        break;
    case GW_AT_REPORT_PDU: {
        gw_status_t report;
        if (gw_status_decode(line, &report))
            mailbox_delivery(report.mr, report.status, report.delivered_at);
        break;
    }
    case GW_AT_PROMPT:
        result.prompt = true;
        break;
    case GW_AT_REFERENCE:
        if (sscanf(line, "+CMGS: %d", &result.mr) != 1)
            result.mr = -1;
        break;
    case GW_AT_OK:
        result.ok = true;
        break;
    case GW_AT_ERROR:
        result.failed = true;
        snprintf(result.error, sizeof(result.error), "%.63s", line);
        break;
    case GW_AT_OVERFLOW:
        scan_complete = false;
        next_poll = 0;
        rx_error();
        break;
    case GW_AT_CELLULAR_URC:
        if (sscanf(line, "+MIPOPEN: 0,%d", &index) == 1)
            cellular_open_result = index;
        if (!strncmp(line, "+MIPURC: \"disconn\",0,", sizeof("+MIPURC: \"disconn\",0,") - 1) ||
            !strncmp(line, "+MIPURC: \"drop\",0,", sizeof("+MIPURC: \"drop\",0,") - 1))
            cellular_disconnected = true;
        if (!strncmp(line, "+MNTP:", 6))
            snprintf(cellular_time_line, sizeof(cellular_time_line), "%.39s", line);
        break;
    case GW_AT_LINE:
        if (result.read_pdu) {
            result.read_pdu = false;
            if (strlen(line) == strspn(line, "0123456789ABCDEFabcdef"))
                strcpy(result.pdu, line);
        }
        if (!strncmp(line, "+CMGR:", 6))
            result.read_pdu = true;
        if (*listed_bank && sscanf(line, "+CMGL: %d", &index) == 1) {
            push_slot(listed_bank, index);
            if (index >= 0 && first_listed < 0) first_listed = index;
            if (index >= 0 && (unsigned)index < sizeof(seen_slots) * 8)
                seen_slots[index / 8] |= 1u << (index % 8);
        }
        if (result.prefix && !strncmp(line, result.prefix, strlen(result.prefix)))
            snprintf(result.line, sizeof(result.line), "%s", line);
        break;
    default:
        break;
    }
}
static void read_uart(int ms)
{
    uart_event_t e;
    while (uart_events && xQueueReceive(uart_events, &e, 0) == pdTRUE) {
        if (e.type == UART_FIFO_OVF || e.type == UART_BUFFER_FULL) {
            rx_error();
            next_poll = 0;
            scan_complete = false;
            synchronized = false;
            result.failed = true;
            memset(&stream, 0, sizeof(stream));
            stream.discard_line = true;
        }
    }
    uint8_t buf[192];
    int n = uart_read_bytes(hw->modem_uart, buf, sizeof(buf), pdMS_TO_TICKS(ms));
    if (n > 0)
        gw_at_feed(&stream, buf, n, on_line, NULL);
}
// The modem is the only UART owner. While flash commits or a cache scan run on
// the storage worker, keep decoding prompts, direct PDUs and stored notifications.
typedef enum { STORE_INCOMING, STORE_PART, FIND_JOB, CLEAR_SLOTS, UPDATE_RADIO } work_kind_t;
typedef struct {
    work_kind_t kind;
    const char *pdu, *source, *state, *bank, *sim;
    char error[64];
    int reference, slot, signal;
    bool registered, pdu_ready, ok;
    const char *rx_mode, *failure;
    const uint8_t *seen;
    size_t seen_bytes;
    cJSON *job;
    TaskHandle_t owner;
} modem_work_t;
static QueueHandle_t storage_queue;
static void storage_worker(void *unused)
{
    for (;;) {
        modem_work_t *w = NULL;
        if (xQueueReceive(storage_queue, &w, portMAX_DELAY) != pdTRUE)
            continue;
        switch (w->kind) {
        case STORE_INCOMING:
            w->ok = mailbox_receive(w->pdu, w->source, &w->failure);
            break;
        case STORE_PART:
            w->ok = mailbox_part(w->job, w->state, w->reference, w->error);
            break;
        case FIND_JOB:
            w->job = mailbox_next();
            break;
        case CLEAR_SLOTS:
            mailbox_reconcile_slots(w->bank, w->slot, w->seen, w->seen_bytes);
            break;
        case UPDATE_RADIO:
            mailbox_radio(w->sim, w->registered, w->pdu_ready, w->rx_mode, w->signal);
            break;
        }
        xTaskNotifyGive(w->owner);
    }
}
static void storage_wait(modem_work_t *w)
{
    w->owner = xTaskGetCurrentTaskHandle();
    xQueueSend(storage_queue, &w, portMAX_DELAY);
    while (!ulTaskNotifyTake(pdTRUE, 0))
        read_uart(15);
}
static const char *store_incoming(const char *pdu, const char *source)
{
    modem_work_t w = {.kind = STORE_INCOMING, .pdu = pdu, .source = source};
    storage_wait(&w);
    return w.ok ? NULL : w.failure;
}
static void clear_slots(const char *bank_name, int slot, const uint8_t *seen, size_t bytes)
{
    modem_work_t w = {
        .kind = CLEAR_SLOTS, .bank = bank_name, .slot = slot, .seen = seen, .seen_bytes = bytes};
    storage_wait(&w);
}
static bool write_uart(const char *s, size_t n)
{
    return uart_write_bytes(hw->modem_uart, s, n) == (int)n;
}
static bool wait_response(int ms, bool prompt)
{
    TickType_t start = xTaskGetTickCount();
    while (!result.failed && !(prompt ? result.prompt : result.ok) &&
           xTaskGetTickCount() - start < pdMS_TO_TICKS(ms))
        read_uart(30);
    return !result.failed && (prompt ? result.prompt : result.ok);
}
static bool command_with_line(const char *s, const char *prefix, int ms, bool required)
{
    result = (result_t){.prefix = prefix, .mr = -1};
    bool ok = write_uart(s, strlen(s)) && write_uart("\r", 1) && wait_response(ms, false) &&
              (!required || *result.line);
    if (!ok && !result.failed)
        synchronized = false;
    return ok;
}
static bool command(const char *s, const char *prefix, int ms)
{
    return command_with_line(s, prefix, ms, prefix != NULL);
}
static bool optional_command(const char *s, const char *prefix, int ms)
{
    result = (result_t){.prefix = prefix, .mr = -1};
    return write_uart(s, strlen(s)) && write_uart("\r", 1) && wait_response(ms, false) &&
           *result.line;
}
static void resync(void *unused)
{
    synchronized = false;
    write_uart("\x1b", 1);
    TickType_t start = xTaskGetTickCount();
    while (xTaskGetTickCount() - start < pdMS_TO_TICKS(350))
        read_uart(30);
    synchronized = command("AT+CSQ", "+CSQ:", 2000);
}
static bool query_card(char id[32])
{
    if (!command("AT+ICCID", "+ICCID:", 2000) && (!synchronized || !command("AT+CCID", "+CCID:", 2000)))
        return false;
    const char *v = strchr(result.line, ':');
    if (!v)
        return false;
    v += 1 + strspn(v + 1, " \"");
    size_t n = strspn(v, "0123456789Ff");
    if (n < 15 || n > 23)
        return false;
    memcpy(id, v, n);
    id[n] = 0;
    return true;
}
static bool same_card(void)
{
    char id[32];
    return *seen_card && query_card(id) && !strcmp(seen_card, id);
}
static bool select_bank(const char *b)
{
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+CPMS=\"%s\"", b);
    if (!command(cmd, NULL, 3000))
        return false;
    strcpy(bank, b);
    return true;
}
static bool scan_bank(const char *b, bool read_supported);
static bool read_test(void) { return command("AT+CMGR=?", NULL, 2000); }
static bool cnmi(int mt)
{
    char cmd[32], fallback[32];
    snprintf(cmd, sizeof(cmd), "AT+CNMI=2,%d,0,2,0", mt);
    if (command(cmd, NULL, 2000))
        return true;
    snprintf(fallback, sizeof(fallback), "AT+CNMI=2,%d,0,0,0", mt);
    return command(fallback, NULL, 2000);
}
static bool stored_notice(void) { return cnmi(1); }
static bool direct_mode(void)
{
    int mode, mt;
    return cnmi(2) && command("AT+CNMI?", "+CNMI:", 2000) &&
           sscanf(result.line, "+CNMI: %d,%d", &mode, &mt) == 2 && mode == 2 && mt == 2;
}
static void poll_radio(void)
{
    char id[32] = "", op[32] = "", number[32] = "";
    int signal = -1, reg = -1, act = -1, attached = -1;
    resync(NULL);
    gw_status_set(GW_MODEM_RESPONDING, synchronized);
    ready = false;
    bool pdu = false;
    const char *rx = "modem_offline";
    if (!synchronized)
        goto done;
    if (!command("ATE0", NULL, 1500))
        goto done;
    if (!identified) {
        if (command("AT+CGMM", "", 2000)) {
            records_lock();
            snprintf(model, sizeof(model), "%.63s", result.line);
            records_unlock();
        }
        if (command("AT+CGMR", "", 2000)) {
            records_lock();
            snprintf(revision, sizeof(revision), "%.63s", result.line);
            records_unlock();
        }
        identified = synchronized && *model && *revision;
        command("AT+CMGF=?", "+CMGF:", 2000);
        if (synchronized)
            command("AT+CPMS=?", "+CPMS:", 2000);
        if (synchronized)
            command("AT+CNMI=?", "+CNMI:", 2000);
        if (synchronized)
            command("AT+CMGL=?", "+CMGL:", 2000);
    }
    rx = "sim_unknown";
    if (!synchronized || !command("AT+CPIN?", "+CPIN:", 2000)) {
        if (strstr(result.error, "not inserted") || !strcmp(result.error, "+CME ERROR: 10"))
            rx = "sim_absent";
        goto done;
    }
    gw_sim_state_t sim_state = gw_at_sim_state(result.line);
    if (sim_state == GW_SIM_PIN_REQUIRED) { rx = "sim_pin"; goto done; }
    if (sim_state == GW_SIM_PUK_REQUIRED) { rx = "sim_puk"; goto done; }
    if (sim_state != GW_SIM_READY || !query_card(id)) goto done;
    // CNUM is carrier-dependent and may return OK without a number.
    if (optional_command("AT+CNUM", "+CNUM:", 2000))
        gw_at_cnum_number(result.line, number, sizeof(number));
    if (strcmp(blocked_card, id)) {
        records_lock();
        nblocked = 0;
        records_unlock();
        strcpy(blocked_card, id);
    }
    if (strcmp(id, seen_card)) {
        if (*seen_card && ndirect) {
            direct_loss(ndirect);
            ndirect = 0;
        }
        nslots = 0;
        next_poll = 0;
    }
    if (command("AT+CEREG?", "+CEREG:", 2000)) {
        int n = 0;
        if (sscanf(result.line, "+CEREG: %d,%d", &n, &reg) != 2)
            reg = -1;
        int commas = 0;
        for (const char *q = result.line; *q; q++)
            if (*q == ',') commas++;
        if (commas >= 4) {
            const char *q = strrchr(result.line, ',');
            if (q && q[1] >= '0' && q[1] <= '9')
                act = atoi(q + 1);
        }
    }
    if ((reg == 1 || reg == 5) && optional_command("AT+COPS?", "+COPS:", 3000)) {
        const char *q = strchr(result.line, '"');
        if (q) {
            const char *e = strchr(q + 1, '"');
            if (e) {
                size_t len = (size_t)(e - q - 1);
                if (len >= sizeof(op)) len = sizeof(op) - 1;
                memcpy(op, q + 1, len);
                op[len] = 0;
                const char *comma = strchr(e + 1, ',');
                if (comma && comma[1] >= '0' && comma[1] <= '9')
                    act = atoi(comma + 1);
            }
        }
    }
    if (optional_command("AT+CGATT?", "+CGATT:", 2000)) {
        int value = -1;
        if (sscanf(result.line, "+CGATT: %d", &value) == 1)
            attached = value;
    }
    if (command("AT+CSQ", "+CSQ:", 2000))
        sscanf(result.line, "+CSQ: %d", &signal);
    pdu = command("AT+CMGF=0", NULL, 2000) && command("AT+CMGF?", "+CMGF:", 2000) &&
          strstr(result.line, ": 0");
    rx = "pdu_unavailable";
    if (pdu && synchronized) {
        strcpy(seen_card, id);
        // On an empty bank the read command capability plus a real successful
        // listing is the strongest non-destructive check available.
        const gw_rx_probe_t probe = {&synchronized, read_test, scan_bank, stored_notice, direct_mode};
        rx = gw_probe_rx_mode(&probe);
    }
    ready = pdu && synchronized;
done:
    strcpy(seen_card, id);
    bool registered = reg == 1 || reg == 5;
    __atomic_store_n(&cellular_registered, registered && synchronized, __ATOMIC_RELAXED);
    records_lock();
    snprintf(cell_operator, sizeof(cell_operator), "%s", op);
    snprintf(cell_number, sizeof(cell_number), "%s", number);
    cell_act = act;
    cell_reg_state = reg;
    cell_attached = attached;
    records_unlock();
    modem_work_t w = {.kind = UPDATE_RADIO,
                      .sim = id,
                      .registered = registered,
                      .pdu_ready = ready,
                      .rx_mode = rx,
                      .signal = signal};
    storage_wait(&w);
    next_poll = monotime() + 20;
}
static bool scan_bank(const char *b, bool read_supported)
{
    if (!select_bank(b))
        return false;
    first_listed = -1;
    strcpy(listed_bank, b);
    memset(seen_slots, 0, sizeof(seen_slots));
    scan_complete = true;
    bool listed = command("AT+CMGL=4", NULL, 6000);
    listed_bank[0] = 0;
    if (!listed || !scan_complete || !same_card()) return false;
    clear_slots(b, -1, seen_slots, sizeof(seen_slots));
    records_lock();
    for (int i = nblocked - 1; i >= 0; i--) {
        slot_t slot = blocked[i].slot;
        if (!strcmp(slot.bank, b) && (unsigned)slot.index < sizeof(seen_slots) * 8 &&
            !(seen_slots[slot.index / 8] & (1u << (slot.index % 8))))
            blocked[i] = blocked[--nblocked];
    }
    records_unlock();
    if (first_listed < 0) return read_supported;
    // Some firmware supports reading stored messages but rejects the test form.
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+CMGR=%d", first_listed);
    bool readable = command(cmd, "+CMGR:", 3500) && *result.pdu;
    if (!readable) {
        slot_t slot = {.index = first_listed};
        strcpy(slot.bank, b);
        slot_result(slot, "slot_read_failed");
    }
    return readable;
}
static void read_slot(slot_t s)
{
    if (!same_card()) {
        next_poll = 0;
        return;
    }
    if (!select_bank(s.bank)) {
        slot_result(s, "slot_read_failed");
        return;
    }
    char cmd[32], source[32];
    snprintf(cmd, sizeof(cmd), "AT+CMGR=%d", s.index);
    if (!command(cmd, "+CMGR:", 3500) || !*result.pdu) {
        slot_result(s, "slot_read_failed");
        return;
    }
    char hex[512];
    strcpy(hex, result.pdu);
    snprintf(source, sizeof(source), "%s/%d", s.bank, s.index);
    const char *failure = store_incoming(hex, source);
    slot_result(s, failure);
    if (failure) return;
    if (!same_card() || !command(cmd, "+CMGR:", 3500) || strcmp(hex, result.pdu))
        return;
    snprintf(cmd, sizeof(cmd), "AT+CMGD=%d", s.index);
    if (command(cmd, NULL, 3500))
        clear_slots(s.bank, s.index, NULL, 0);
}
static bool stage(void *ctx, const char *pdu, size_t bytes)
{
    if (!same_card()) {
        next_poll = 0;
        return false;
    }
    char cmd[40];
    snprintf(cmd, sizeof(cmd), "AT+CMGS=%u\r", (unsigned)bytes);
    result = (result_t){.mr = -1};
    return write_uart(cmd, strlen(cmd)) && wait_response(5000, true) && write_uart(pdu, strlen(pdu));
}
static gw_submit_result_t submit(void *ctx, int *mr)
{
    result = (result_t){.mr = -1};
    if (!write_uart("\x1a", 1))
        return GW_MODEM_UNCERTAIN;
    bool ok = wait_response(90000, false);
    *mr = result.mr;
    if (ok && *mr >= 0)
        return GW_MODEM_ACCEPTED;
    int code = -1;
    if (sscanf(result.error, "+CMS ERROR: %d", &code) == 1 &&
        (code == 302 || code == 303 || code == 304 || code == 305 || code == 330))
        return GW_MODEM_DEFINITE_REJECTION;
    return GW_MODEM_UNCERTAIN;
}
static bool persist(void *ctx, gw_part_state_t state, int mr)
{
    const char *s = state == GW_PART_ARMED       ? "armed"
                    : state == GW_PART_SUBMITTED ? "submitted"
                    : state == GW_PART_REJECTED  ? "failed"
                                                 : "unknown";
    modem_work_t w = {.kind = STORE_PART, .job = ctx, .state = s, .reference = mr};
    snprintf(w.error, sizeof(w.error), "%s", result.error);
    storage_wait(&w);
    return w.ok;
}
static void send_next(void)
{
    modem_work_t w = {.kind = FIND_JOB};
    storage_wait(&w);
    cJSON *r = w.job;
    if (!r)
        return;
    gw_pdus_t *p = malloc(sizeof(*p));
    unsigned part = numval(r, "parts_submitted");
    const char *id = strval(r, "id");
    uint8_t ref = (uint8_t)strtoul(id + strlen(id) - 2, NULL, 16);
    if (p && !gw_encode(strval(r, "to"), strval(r, "text"), ref, p) && part < p->count) {
        gw_send_ports_t ports = {r, stage, resync, persist, submit};
        gw_send_part(GW_PART_PENDING, p->hex[part], p->tpdu[part], &ports);
    }
    free(p);
    cJSON_Delete(r);
}
static void store_directs(void)
{
    while (ndirect) {
        if (store_incoming(directs[0], "direct"))
            direct_loss(1);
        memmove(directs, directs + 1, --ndirect * sizeof(*directs));
    }
}

typedef enum { CELL_OPEN, CELL_SEND, CELL_READ, CELL_CLOSE, CELL_TIME } cellular_action_t;
typedef struct {
    cellular_action_t action;
    const char *host;
    uint16_t port;
    const unsigned char *send;
    unsigned char *receive;
    size_t length;
    int result;
    time_t time;
} cellular_work_t;

// Keep the hexadecimal AT response within the line parser's 512-byte buffer.
enum { CELLULAR_CHUNK_BYTES = 230 };

static void close_cellular_socket(void)
{
    cellular_open = false;
    if (!synchronized)
        resync(NULL);
    if (synchronized)
        command("AT+MIPCLOSE=0", NULL, 2000);
}

static bool open_cellular_socket(const char *host, uint16_t port)
{
    if (cellular_open || !synchronized || !gw_modem_cellular_ready())
        return false;
    char cmd[212];
    int n = snprintf(cmd, sizeof(cmd), "AT+MIPOPEN=0,\"TCP\",\"%s\",%u,12,2", host, (unsigned)port);
    if (n < 0 || (size_t)n >= sizeof(cmd) ||
        !command("AT+MIPCFG=\"encoding\",0,1,1", NULL, 2000) ||
        !command("AT+MIPCFG=\"autofree\",0,1", NULL, 2000))
        return false;
    cellular_disconnected = false;
    cellular_open_result = -1;
    if (command(cmd, NULL, 2000)) {
        int64_t deadline = monotime() + 14;
        while (synchronized && cellular_open_result < 0 && monotime() < deadline) {
            read_uart(30);
            store_directs();
        }
        cellular_open = synchronized && cellular_open_result == 0 && !cellular_disconnected;
    }
    if (!cellular_open)
        close_cellular_socket();
    return cellular_open;
}

static int send_cellular_bytes(const unsigned char *bytes, size_t length)
{
    if (!synchronized || cellular_disconnected)
        return -1;
    if (length > CELLULAR_CHUNK_BYTES)
        length = CELLULAR_CHUNK_BYTES;
    char hex[CELLULAR_CHUNK_BYTES * 2 + 1], cmd[sizeof(hex) + 32];
    hex_bytes(hex, bytes, length);
    snprintf(cmd, sizeof(cmd), "AT+MIPSEND=0,%u,\"%s\"", (unsigned)length, hex);
    int sent;
    if (!command(cmd, "+MIPSEND:", 2000) || sscanf(result.line, "+MIPSEND: 0,%d", &sent) != 1 ||
        sent <= 0 || (size_t)sent > length)
        return -1;
    return sent;
}

static int read_cellular_bytes(unsigned char *bytes, size_t length)
{
    if (!synchronized)
        return -1;
    if (length > CELLULAR_CHUNK_BYTES)
        length = CELLULAR_CHUNK_BYTES;
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+MIPRD=0,%u", (unsigned)length);
    if (!command_with_line(cmd, "+MIPRD:", 2000, false))
        return -1;
    int count = gw_cellular_decode_read(result.line, bytes, length);
    return !count && cellular_disconnected ? -1 : count;
}

static time_t cellular_network_time(void)
{
    if (!synchronized || !gw_modem_cellular_ready())
        return 0;
    *cellular_time_line = 0;
    if (!command("AT+MNTP=\"pool.ntp.org\",123,0,12", NULL, 2000))
        return 0;
    int64_t deadline = monotime() + 14;
    while (synchronized && !*cellular_time_line && monotime() < deadline) {
        read_uart(30);
        store_directs();
    }
    return gw_cellular_parse_ntp(cellular_time_line);
}

static void run_cellular_work(void)
{
    cellular_work_t *w;
    if (xQueueReceive(cellular_queue, &w, 0) != pdTRUE)
        return;
    switch (w->action) {
    case CELL_OPEN: w->result = open_cellular_socket(w->host, w->port); break;
    case CELL_SEND: w->result = cellular_open ? send_cellular_bytes(w->send, w->length) : -1; break;
    case CELL_READ: w->result = cellular_open ? read_cellular_bytes(w->receive, w->length) : -1; break;
    case CELL_CLOSE: if (cellular_open) close_cellular_socket(); break;
    case CELL_TIME: w->time = cellular_network_time(); break;
    }
    xSemaphoreGive(cellular_done);
}

static bool request_cellular_work(cellular_work_t *w)
{
    if (!cellular_queue || xQueueSend(cellular_queue, &w, 0) != pdPASS)
        return false;
    return xSemaphoreTake(cellular_done, portMAX_DELAY) == pdTRUE;
}

bool gw_modem_cellular_ready(void)
{
    return __atomic_load_n(&cellular_registered, __ATOMIC_RELAXED);
}

bool gw_modem_cellular_open(const char *host, uint16_t port)
{
    cellular_work_t w = {.action = CELL_OPEN, .host = host, .port = port};
    return request_cellular_work(&w) && w.result;
}

int gw_modem_cellular_send(const unsigned char *data, size_t length)
{
    if (!length) return 0;
    cellular_work_t w = {.action = CELL_SEND, .send = data, .length = length};
    return request_cellular_work(&w) ? w.result : -1;
}

int gw_modem_cellular_read(unsigned char *data, size_t length)
{
    if (!length) return 0;
    cellular_work_t w = {.action = CELL_READ, .receive = data, .length = length};
    return request_cellular_work(&w) ? w.result : -1;
}

void gw_modem_cellular_close(void)
{
    cellular_work_t w = {.action = CELL_CLOSE};
    request_cellular_work(&w);
}

time_t gw_modem_cellular_time(void)
{
    cellular_work_t w = {.action = CELL_TIME};
    return request_cellular_work(&w) ? w.time : 0;
}

static void run_probe(void *arg)
{
    hw = arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    for (;;) {
        if (!cellular_open && (__atomic_exchange_n(&requested, 0, __ATOMIC_RELAXED) ||
                              monotime() >= next_poll || !synchronized))
            poll_radio();
        if (ready && synchronized && nslots) {
            slot_t s = slots[0];
            memmove(slots, slots + 1, --nslots * sizeof(*slots));
            read_slot(s);
        }
        store_directs();
        run_cellular_work();
        if (!cellular_open && ready && synchronized)
            send_next();
        read_uart(cellular_open ? 20 : 250);
    }
}
esp_err_t gw_modem_probe_start(const gw_board_profile_t *board)
{
    uart_config_t uart = {
        .baud_rate = board->baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = gpio_set_level(board->enable_gpio, board->enable_level);
    if (err == ESP_OK)
        err = gpio_set_direction(board->enable_gpio, GPIO_MODE_OUTPUT);
    if (err == ESP_OK)
        err = uart_param_config(board->modem_uart, &uart);
    if (err == ESP_OK)
        err = uart_set_pin(board->modem_uart, board->tx_gpio, board->rx_gpio, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
    if (err == ESP_OK)
        err = uart_driver_install(board->modem_uart, 8192, 0, 24, &uart_events, 0);
    if (err != ESP_OK)
        return err;
    storage_queue = xQueueCreate(1, sizeof(modem_work_t *));
    cellular_queue = xQueueCreate(1, sizeof(cellular_work_t *));
    cellular_done = xSemaphoreCreateBinary();
    if (!storage_queue || !cellular_queue || !cellular_done ||
        xTaskCreate(storage_worker, "gw_sms_store", 6144, NULL, 4, &store_handle) != pdPASS) {
        goto fail;
    }
    if (xTaskCreate(run_probe, "gw_modem", 8192, (void *)board, 6, &modem_handle) != pdPASS) {
        vTaskDelete(store_handle);
        store_handle = NULL;
        goto fail;
    }
    return ESP_OK;
fail:
    if (storage_queue) vQueueDelete(storage_queue);
    if (cellular_queue) vQueueDelete(cellular_queue);
    if (cellular_done) vSemaphoreDelete(cellular_done);
    cellular_queue = NULL;
    uart_driver_delete(board->modem_uart);
    return ESP_ERR_NO_MEM;
}
