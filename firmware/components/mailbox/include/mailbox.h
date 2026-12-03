#pragma once
#include "pdu.h"
#include "records.h"
void mailbox_radio(const char *sim, bool registered, bool pdu, const char *rx, int signal);
cJSON *mailbox_status(void);
int mailbox_enqueue(const char *owner, const char *key, const cJSON *body, cJSON **reply);
int mailbox_scheduled_receipt(const char *run_id, const cJSON *schedule, int64_t scheduled_at,
                              cJSON **reply);
cJSON *mailbox_public(const cJSON *row, bool admin, bool detail);
cJSON *mailbox_page(int kind, unsigned cursor, int offset, int limit, const char *filter, bool unread,
                    bool with_total);
int mailbox_edit(const char *id, bool remove, bool read, bool confirmed);
bool mailbox_receive(const char *hex, const char *source, const char **failure);
cJSON *mailbox_next(void);
void mailbox_audit(const char *req, const char *owner, const char *path, int result);
void mailbox_failure(const char *request, const char *owner, const char *operation, int status, const char *reason, bool persist);
cJSON *mailbox_audit_page(void);
void mailbox_recover(void);
int mailbox_cancel(const char *id);
bool mailbox_part(cJSON *job, const char *state, int mr, const char *error);
bool mailbox_delivery(int mr, int status, const char *delivered_at);
const char *mailbox_sim(void);
void mailbox_client_limits(int *minute, int *day);
void mailbox_limits(int *minute, int *day);
void mailbox_collect(bool local_only);
void mailbox_reconcile_slots(const char *bank, int cleared, const uint8_t *seen, size_t bytes);
void mailbox_forget_text(cJSON *row);
