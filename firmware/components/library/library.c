#include "library.h"
#include "json_store.h"
#include "pdu.h"
#include "values.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONTACTS_MAX 30
#define TEMPLATES_MAX 12
#define CONTACT_PATH "/sms/contacts.json"
#define TEMPLATE_PATH "/sms/templates.json"

typedef enum { CONTACTS, TEMPLATES, KIND_INVALID } kind_t;

static kind_t parse_kind(const char *kind)
{
    if (kind && !strcmp(kind, "contacts"))
        return CONTACTS;
    if (kind && !strcmp(kind, "templates"))
        return TEMPLATES;
    return KIND_INVALID;
}

static const char *path_for(kind_t kind)
{
    return kind == CONTACTS ? CONTACT_PATH : TEMPLATE_PATH;
}

static const char *prefix_for(kind_t kind)
{
    return kind == CONTACTS ? "con_" : "tpl_";
}

static int max_for(kind_t kind)
{
    return kind == CONTACTS ? CONTACTS_MAX : TEMPLATES_MAX;
}

static cJSON *load_items(kind_t kind)
{
    cJSON *root = gw_json_load(path_for(kind));
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        root = cJSON_CreateObject();
    }
    if (!root)
        return NULL;
    cJSON *items = cJSON_GetObjectItem(root, "items");
    if (!cJSON_IsArray(items)) {
        cJSON_DeleteItemFromObject(root, "items");
        items = cJSON_AddArrayToObject(root, "items");
    }
    if (!items) {
        cJSON_Delete(root);
        return NULL;
    }
    return root;
}

static cJSON *items_of(cJSON *root)
{
    return cJSON_GetObjectItem(root, "items");
}

static int error_reply(cJSON **reply, int status, const char *code)
{
    *reply = cJSON_CreateObject();
    if (*reply)
        setstr(*reply, "code", code);
    return status;
}

static bool name_ok(const char *name)
{
    size_t n = strlen(name);
    return n > 0 && n <= 40;
}

static int find_item(cJSON *items, const char *id)
{
    cJSON *item = NULL;
    int index = 0;
    cJSON_ArrayForEach(item, items) {
        if (!strcmp(strval(item, "id"), id))
            return index;
        index++;
    }
    return -1;
}

static bool contact_duplicate(cJSON *items, const char *phone, const char *except)
{
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        if (!strcmp(strval(item, "phone"), phone) &&
            (!except || strcmp(strval(item, "id"), except)))
            return true;
    }
    return false;
}

static bool text_valid(const char *text)
{
    gw_pdus_t *pdus = malloc(sizeof(*pdus));
    if (!pdus)
        return false;
    const char *error = gw_encode("+8613800000000", text, 0, pdus);
    free(pdus);
    return error == NULL;
}

static int save_items(kind_t kind, cJSON *root)
{
    if (!gw_json_save(path_for(kind), root))
        return 507;
    return 0;
}

static int create(kind_t kind, const cJSON *body, cJSON **reply)
{
    cJSON *root = load_items(kind);
    cJSON *items = items_of(root);
    if (!root || !items) {
        cJSON_Delete(root);
        return error_reply(reply, 507, "STORAGE_FULL");
    }
    if (cJSON_GetArraySize(items) >= max_for(kind)) {
        cJSON_Delete(root);
        return error_reply(reply, 409, "LIBRARY_FULL");
    }
    const char *name = strval(body, "name");
    if (!name_ok(name)) {
        cJSON_Delete(root);
        return error_reply(reply, 422, "INVALID_INPUT");
    }
    cJSON *item = cJSON_CreateObject();
    char id[37];
    snprintf(id, sizeof(id), "%s", prefix_for(kind));
    random_hex(id + 4, 16);
    if (!item) {
        cJSON_Delete(root);
        return error_reply(reply, 507, "STORAGE_FULL");
    }
    setstr(item, "id", id);
    setstr(item, "name", name);
    setnum(item, "created", utc_now());
    if (kind == CONTACTS) {
        char phone[18];
        const char *group = strval(body, "group");
        if (!gw_phone(strval(body, "phone"), phone)) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return error_reply(reply, 422, "INVALID_NUMBER");
        }
        if (strlen(group) > 20) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return error_reply(reply, 422, "INVALID_INPUT");
        }
        if (contact_duplicate(items, phone, NULL)) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return error_reply(reply, 409, "DUPLICATE_CONTACT");
        }
        setstr(item, "phone", phone);
        setstr(item, "group", group);
        setnum(item, "used_at", 0);
    } else {
        const char *text = strval(body, "text");
        if (!*text) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return error_reply(reply, 422, "EMPTY_TEXT");
        }
        if (!text_valid(text)) {
            cJSON_Delete(item);
            cJSON_Delete(root);
            return error_reply(reply, 422, "SMS_TOO_LONG");
        }
        setstr(item, "text", text);
        setnum(item, "updated", utc_now());
    }
    cJSON_AddItemToArray(items, item);
    int status = save_items(kind, root);
    if (status) {
        cJSON_Delete(root);
        return error_reply(reply, status, "STORAGE_FULL");
    }
    *reply = cJSON_Duplicate(item, true);
    cJSON_Delete(root);
    return *reply ? 200 : 507;
}

int library_create(const char *kind_name, const cJSON *body, cJSON **reply)
{
    *reply = NULL;
    kind_t kind = parse_kind(kind_name);
    if (kind == KIND_INVALID || !cJSON_IsObject(body))
        return error_reply(reply, 400, "INVALID_INPUT");
    return create(kind, body, reply);
}

int library_update(const char *kind_name, const char *id, const cJSON *body, cJSON **reply)
{
    *reply = NULL;
    kind_t kind = parse_kind(kind_name);
    if (kind == KIND_INVALID || !id || !cJSON_IsObject(body))
        return error_reply(reply, 400, "INVALID_INPUT");
    cJSON *root = load_items(kind);
    cJSON *items = items_of(root);
    int index = items ? find_item(items, id) : -1;
    if (index < 0 || strncmp(id, prefix_for(kind), 4) || strlen(id) != 36) {
        cJSON_Delete(root);
        return error_reply(reply, 404, "NOT_FOUND");
    }
    cJSON *item = cJSON_GetArrayItem(items, index);
    if (!item) {
        cJSON_Delete(root);
        return error_reply(reply, 404, "NOT_FOUND");
    }
    const char *name = strval(body, "name");
    if (cJSON_HasObjectItem(body, "name") && !name_ok(name)) {
        cJSON_Delete(root);
        return error_reply(reply, 422, "INVALID_INPUT");
    }
    if (cJSON_HasObjectItem(body, "name"))
        setstr(item, "name", name);
    if (kind == CONTACTS) {
        if (cJSON_HasObjectItem(body, "phone")) {
            char phone[18];
            if (!gw_phone(strval(body, "phone"), phone)) {
                cJSON_Delete(root);
                return error_reply(reply, 422, "INVALID_NUMBER");
            }
            if (contact_duplicate(items, phone, id)) {
                cJSON_Delete(root);
                return error_reply(reply, 409, "DUPLICATE_CONTACT");
            }
            setstr(item, "phone", phone);
        }
        if (cJSON_HasObjectItem(body, "group")) {
            const char *group = strval(body, "group");
            if (strlen(group) > 20) {
                cJSON_Delete(root);
                return error_reply(reply, 422, "INVALID_INPUT");
            }
            setstr(item, "group", group);
        }
    } else if (cJSON_HasObjectItem(body, "text")) {
        const char *text = strval(body, "text");
        if (!*text || !text_valid(text)) {
            cJSON_Delete(root);
            return error_reply(reply, 422, !*text ? "EMPTY_TEXT" : "SMS_TOO_LONG");
        }
        setstr(item, "text", text);
        setnum(item, "updated", utc_now());
    }
    int status = save_items(kind, root);
    if (status) {
        cJSON_Delete(root);
        return error_reply(reply, status, "STORAGE_FULL");
    }
    *reply = cJSON_Duplicate(item, true);
    cJSON_Delete(root);
    return *reply ? 200 : 507;
}

int library_delete(const char *kind_name, const char *id)
{
    kind_t kind = parse_kind(kind_name);
    if (kind == KIND_INVALID || !id || strncmp(id, prefix_for(kind), 4) ||
        strlen(id) != 36)
        return 404;
    cJSON *root = load_items(kind);
    cJSON *items = items_of(root);
    int index = items ? find_item(items, id) : -1;
    if (index < 0) {
        cJSON_Delete(root);
        return 404;
    }
    cJSON_DeleteItemFromArray(items, index);
    int status = save_items(kind, root);
    cJSON_Delete(root);
    return status ? 507 : 200;
}

void library_touch(const char *phone)
{
    char normalized[18];
    if (!gw_phone(phone, normalized))
        return;
    cJSON *root = load_items(CONTACTS);
    cJSON *items = items_of(root);
    bool changed = false;
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        if (!strcmp(strval(item, "phone"), normalized)) {
            setnum(item, "used_at", utc_now());
            changed = true;
            break;
        }
    }
    if (changed)
        save_items(CONTACTS, root);
    cJSON_Delete(root);
}

cJSON *library_page(void)
{
    cJSON *out = cJSON_CreateObject();
    if (!out)
        return NULL;
    cJSON *contacts = cJSON_AddArrayToObject(out, "contacts");
    cJSON *templates = cJSON_AddArrayToObject(out, "templates");
    if (!contacts || !templates) {
        cJSON_Delete(out);
        return NULL;
    }
    cJSON *source = load_items(CONTACTS);
    cJSON *items = source ? items_of(source) : NULL;
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, items)
        cJSON_AddItemToArray(contacts, cJSON_Duplicate(item, true));
    cJSON_Delete(source);
    source = load_items(TEMPLATES);
    items = source ? items_of(source) : NULL;
    cJSON_ArrayForEach(item, items)
        cJSON_AddItemToArray(templates, cJSON_Duplicate(item, true));
    cJSON_Delete(source);
    return out;
}

static int import_kind(kind_t kind, const cJSON *items)
{
    if (!cJSON_IsArray(items) || cJSON_GetArraySize(items) > max_for(kind))
        return 422;
    cJSON *root = cJSON_CreateObject();
    if (!root)
        return 507;
    cJSON *copy = cJSON_AddArrayToObject(root, "items");
    if (!copy) {
        cJSON_Delete(root);
        return 507;
    }
    cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        if (!cJSON_IsObject(item)) {
            cJSON_Delete(root);
            return 422;
        }
        cJSON_AddItemToArray(copy, cJSON_Duplicate(item, true));
    }
    int status = save_items(kind, root) ? 507 : 0;
    cJSON_Delete(root);
    return status;
}

int library_import(const cJSON *data)
{
    if (!cJSON_IsObject(data))
        return 422;
    const cJSON *contacts = cJSON_GetObjectItemCaseSensitive(data, "contacts");
    const cJSON *templates = cJSON_GetObjectItemCaseSensitive(data, "templates");
    int status = contacts ? import_kind(CONTACTS, contacts) : 0;
    if (!status && templates)
        status = import_kind(TEMPLATES, templates);
    return status;
}
