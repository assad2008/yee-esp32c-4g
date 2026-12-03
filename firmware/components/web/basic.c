#include "basic.h"
#include "wifi_manager.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern const char *web_setup_nonce(void);
static void chunk(httpd_req_t *r, const char *s) { httpd_resp_sendstr_chunk(r, s); }
static void escaped(httpd_req_t *r, const char *s)
{
    const char *start = s;
    for (; *s; s++) {
        const char *v = *s == '<'   ? "&lt;"
                        : *s == '>' ? "&gt;"
                        : *s == '&' ? "&amp;"
                        : *s == '"' ? "&quot;"
                        : *s == 39  ? "&#39;"
                                    : NULL;
        if (v) {
            if (s > start)
                httpd_resp_send_chunk(r, start, s - start);
            chunk(r, v);
            start = s + 1;
        }
    }
    if (s > start)
        httpd_resp_send_chunk(r, start, s - start);
}
static bool unquote(char *s)
{
    char *dst = s;
    while (*s) {
        if (*s == '+') {
            *dst++ = ' ';
            s++;
        } else if (*s == '%') {
            if (!s[1] || !s[2] || strspn(s + 1, "0123456789ABCDEFabcdef") < 2)
                return false;
            char hex[] = {s[1], s[2], 0};
            int c = strtol(hex, NULL, 16);
            if (!c)
                return false;
            *dst++ = (char)c;
            s += 3;
        } else
            *dst++ = *s++;
    }
    *dst = 0;
    return true;
}
cJSON *basic_decode(char *s)
{
    cJSON *o = cJSON_CreateObject();
    char *save = NULL;
    for (char *pair = strtok_r(s, "&", &save); pair; pair = strtok_r(NULL, "&", &save)) {
        char *v = strchr(pair, '=');
        if (!v)
            goto fail;
        *v++ = 0;
        if (!unquote(pair) || !unquote(v) || cJSON_HasObjectItem(o, pair))
            goto fail;
        setstr(o, pair, v);
    }
    return o;
fail:
    cJSON_Delete(o);
    return NULL;
}
static void hidden(httpd_req_t *r, const char *k, const char *v)
{
    chunk(r, "<input type=hidden name='");
    escaped(r, k);
    chunk(r, "' value='");
    escaped(r, v);
    chunk(r, "'>");
}
static void form(httpd_req_t *r, const char *p, const char *m, const char *csrf)
{
    chunk(r, "<form method=post action='/setup/action'>");
    hidden(r, "action", p);
    hidden(r, "method", m);
    hidden(r, "csrf", csrf ? csrf : "");
}
static void save(httpd_req_t *r, const char *label)
{
    chunk(r, "<button>");
    chunk(r, label);
    chunk(r, "</button></form>");
}
static void q(httpd_req_t *r, const char *k, char *v, size_t n)
{
    char b[230];
    *v = 0;
    if (httpd_req_get_url_query_str(r, b, sizeof(b)) == ESP_OK)
        httpd_query_key_value(b, k, v, n);
}
static const char style[] =
    "<style>*{box-sizing:border-box}body{margin:0;color:#172d36;background:#f3f6f5;font:16px/1.6 "
    "system-ui,sans-serif}header{background:#123b39;color:white;padding:15px "
    "max(5vw,18px);font-weight:750;letter-spacing:.03em}header "
    "b{background:#bbf5d5;color:#123b39;border-radius:9px;padding:4px "
    "9px;margin-right:10px}main{max-width:760px;margin:30px auto;padding:0 "
    "16px}article{background:white;border:1px solid "
    "#d9e4df;border-radius:16px;padding:clamp(18px,4vw,32px);margin:14px 0}h1,h2,p{margin:0 0 "
    "14px}h1{font-size:clamp(24px,5vw,34px)}h2{font-size:19px}p,small{color:#4d6563}a{color:#086549;"
    "text-underline-offset:4px}label{display:block;font-weight:600;margin:12px "
    "0}input,select,textarea,button{font:inherit;border-radius:8px}input:not([type=hidden]),textarea,"
    "select{display:block;width:100%;margin-top:5px;padding:10px;border:1px solid "
    "#b9cbc4}button{padding:9px "
    "18px;background:#086549;color:white;border:0;cursor:pointer;min-height:44px}.alert{padding:12px "
    "16px;background:#fff0ce;color:#603e05;border-radius:10px}</style>";
static void views_wifi(httpd_req_t *r, const char *csrf)
{
    cJSON *s = wifi_status();
    const char *trial = strval(s, "trial");
    chunk(r, "<article><h1>设备配网</h1><p>");
    if (!strcmp(trial, "rolled_back")) {
        int reason = numval(s, "trial_reason");
        if (!strcmp(strval(s, "trial_stage"), "dhcp"))
            chunk(r, "已关联路由器，但未取得 IPv4 地址。请检查路由器 DHCP。");
        else if (reason == 2 || reason == 4)
            chunk(r, reason == 2 ? "认证阶段超时或被路由器断开（reason=2）。"
                                 : "关联阶段超时或被路由器断开（reason=4）。");
        else {
            char detail[96];
            snprintf(detail, sizeof(detail), "未能连接目标 Wi-Fi（reason=%d）。", reason);
            chunk(r, detail);
        }
        chunk(r, " 原 Wi-Fi 设置已保留，可以重新试连。");
    } else if (!strcmp(trial, "save_failed"))
        chunk(r, "已取得地址，但保存配置失败，原 Wi-Fi 设置已保留。");
    else if (!strcmp(trial, "radio_failed"))
        chunk(r, "无线接口未能切换到试连模式，请重试。");
    else if (!strcmp(trial, "testing") || !strcmp(trial, "starting"))
        chunk(r, "正在试连，最长 60 秒。请稍后刷新本页查看结果。");
    else if (!strcmp(trial, "connected"))
        chunk(r, "已保存。请将手机切回同一 Wi-Fi，再打开管理地址。");
    else
        chunk(r, "选择设备要连接的 2.4 GHz 网络，也可以手动输入隐藏网络的名称。");
    chunk(r, "</p>");
    if (flag(s, "wifi_has_ip")) {
        const char *ip = strval(s, "ip");
        chunk(r, "<p>局域网管理地址 <strong>http://");
        escaped(r, ip);
        chunk(r, "/</strong></p>");
    }
    form(r, "/setup/wifi", "POST", csrf);
    chunk(r, "<label>Wi-Fi 名称<input name=ssid maxlength=32 list=nets required "
             "autocomplete=off></label><datalist id=nets>");
    char scan[4];
    q(r, "scan", scan, sizeof(scan));
    bool scanning = false;
    if (*scan) {
        cJSON *a = wifi_networks(&scanning), *item = NULL;
        cJSON_ArrayForEach(item, a)
        {
            chunk(r, "<option value='");
            escaped(r, cJSON_GetStringValue(item));
            chunk(r, "'>");
        }
        cJSON_Delete(a);
    }
    chunk(r, "</datalist><a href='/setup?scan=1'>");
    chunk(r, scanning ? "扫描中，刷新查看结果</a>" : "扫描附近网络</a>");
    chunk(r, "<label>Wi-Fi 密码<input name=password type=password maxlength=63 "
             "autocomplete=new-password placeholder='开放网络可留空'></label>");
    save(r, "试连并保存");
    chunk(r, "<p><a href='/setup'>刷新连接结果</a></p></article>");
    cJSON_Delete(s);
}
esp_err_t basic_page(httpd_req_t *r, const char *notice)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    const char *csrf = web_setup_nonce();
    chunk(r, "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport "
             "content='width=device-width,initial-scale=1'><title>短信网关 · 设备配网</title>");
    chunk(r, style);
    chunk(r, "<header><b>4G</b> 短信网关</header><main>");
    if (notice) {
        chunk(r, "<p class=alert>");
        escaped(r, notice);
        chunk(r, "</p>");
    }
    views_wifi(r, csrf);
    chunk(r, "</main></html>");
    return httpd_resp_send_chunk(r, NULL, 0);
}
