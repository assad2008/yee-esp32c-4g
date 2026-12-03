#include "basic.h"
#include "gateway_web.h"
#include <time.h>
#include "config_store.h"
#include "cloud_client.h"
#include "mailbox.h"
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
            *dst++ = c;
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
    chunk(r, "<form method=post action='/basic/action'>");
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
    "text-underline-offset:4px}nav{display:flex;gap:6px;flex-wrap:wrap}nav a{background:#fff;border:1px "
    "solid #d7e4df;padding:8px "
    "13px;border-radius:99px;text-decoration:none}label{display:block;font-weight:600;margin:12px "
    "0}input,select,textarea,button{font:inherit;border-radius:8px}input:not([type=hidden]),textarea,"
    "select{display:block;width:100%;margin-top:5px;padding:10px;border:1px solid "
    "#b9cbc4}button{padding:9px "
    "18px;background:#086549;color:white;border:0;cursor:pointer;min-height:44px}pre{white-space:pre-"
    "wrap;overflow-wrap:anywhere;font:inherit}.row{padding:14px 0;border-top:1px solid "
    "#e3ebe7;overflow-wrap:anywhere}.alert{padding:12px "
    "16px;background:#fff0ce;color:#603e05;border-radius:10px}.hero{background:#204638;color:white}."
    "hero p,.hero "
    "small{color:#d4e7d3}.metrics{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:8px;"
    "margin:16px 0}.metrics>*{background:white;color:#42614b;border:1px solid "
    "#d7e4df;border-radius:12px;padding:14px;text-decoration:none;font-size:13px}.metrics "
    "strong{display:block;font-size:26px;color:#183d31}details{margin:15px "
    "0}summary{cursor:pointer}form+form{margin-top:12px}</style>";
static void views_wifi(httpd_req_t *r, bool ap, const char *csrf)
{
    cJSON *s = wifi_status();
    const char *trial = strval(s, "trial");
    chunk(r, "<article><h1>");
    chunk(r, ap ? "设备配网" : "更换 Wi-Fi");
    chunk(r, "</h1><p>");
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
    form(r, ap ? "/setup/wifi" : "/settings/wifi/test", "POST", csrf);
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
    chunk(r, "</datalist><a href='");
    chunk(r, ap ? "/setup?scan=1" : "/basic?box=settings&amp;scan=1");
    chunk(r, scanning ? "'>扫描中，刷新查看结果</a>" : "'>扫描附近网络</a>");
    chunk(r, "<label>Wi-Fi 密码<input name=password type=password maxlength=63 "
             "autocomplete=new-password placeholder='开放网络可留空'></label>");
    save(r, "试连并保存");
    chunk(r, "<p><a href='");
    chunk(r, ap ? "/setup" : "/basic?box=settings");
    chunk(r, "'>刷新连接结果</a></p></article>");
    cJSON_Delete(s);
}
static void key_settings(httpd_req_t *r, const char *csrf)
{
    chunk(r, "<article><h2>业务 API Key</h2>");
    cJSON *a = auth_keys(), *v = NULL;
    cJSON_ArrayForEach(v, a)
    {
        chunk(r, "<div class=row>");
        escaped(r, strval(v, "owner"));
        chunk(r, " · ");
        escaped(r, strval(v, "id"));
        char path[80];
        snprintf(path, sizeof(path), "/admin/keys/%s", strval(v, "id"));
        chunk(r, "<details><summary>撤销凭据</summary>");
        form(r, path, "DELETE", csrf);
        save(r, "确认撤销");
        chunk(r, "</details></div>");
    }
    cJSON_Delete(a);
    form(r, "/admin/keys", "POST", csrf);
    chunk(r, "<label>调用方标识<input name=owner required maxlength=40 placeholder='例如 "
             "workbench'></label>");
    save(r, "签发 Key");
    chunk(r, "</article>");
}
static void settings(httpd_req_t *r, const char *csrf)
{
    views_wifi(r, false, csrf);
    chunk(r, "<article><h2>云同步</h2><p>Wi-Fi 断开时，可使用 SIM 卡流量同步。</p>");
    form(r, "/admin/settings", "PATCH", csrf);
    chunk(r, "<label>允许使用蜂窝网络同步<select name=allow_cellular_sync>");
    bool cellular = cloud_cellular_allowed();
    chunk(r, cellular ? "<option value=no>关闭</option><option value=yes selected>开启</option>" :
                       "<option value=no selected>关闭</option><option value=yes>开启</option>");
    chunk(r, "</select></label>");
    save(r, "保存云同步设置");
    chunk(r, "</article>");
    chunk(r, "<article><h2>资源地址</h2><form id=cdn method=post action=/basic/action>");
    hidden(r, "csrf", csrf);
    hidden(r, "action", "/admin/assets/test");
    chunk(r, "<label>HTTPS CDN 基址<input type=url name=asset_base_url required "
             "placeholder='https://cdn.example.com/4gwifi/'></label><button "
             "type=submit>校验并保存</button><output></output></form>");
    form(r, "/admin/settings", "PATCH", csrf);
    hidden(r, "reset_assets", "yes");
    save(r, "恢复本机界面");
    chunk(r, "</article><article><h2>发送限额</h2>");
    int m, d;
    mailbox_limits(&m, &d);
    char nums[256];
    form(r, "/admin/settings", "PATCH", csrf);
    snprintf(nums, sizeof(nums),
             "<label>每分钟可受理段数<input type=number name=minute value=%d min=1 "
             "max=100></label><label>滚动 24 小时段数<input type=number name=day value=%d min=1 "
             "max=10000></label>",
             m, d);
    chunk(r, nums);
    save(r, "保存限额");
    chunk(r, "</article><article><h2>管理员密码</h2>");
    form(r, "/admin/password", "POST", csrf);
    chunk(r, "<label>当前密码<input type=password name=old required></label><label>新密码<input "
             "name=password type=password minlength=10 required></label>");
    save(r, "修改密码");
    chunk(r, "</article>");
    key_settings(r, csrf);
}
static const char *status_text(const char *v)
{
    const char *labels[][2] = {{"submitted", "已提交运营商 · 送达未确认"},
                               {"queued", "排队中"},
                               {"sending", "正在发送"},
                               {"unknown", "结果待核实"},
                               {"failed", "发送失败"},
                               {"expired", "等待超时"},
                               {"partial", "部分提交"},
                               {"waiting_network", "等待网络或原 SIM"}};
    for (unsigned i = 0; i < 8; i++)
        if (!strcmp(v, labels[i][0]))
            return labels[i][1];
    return v;
}
static void compose(httpd_req_t *r, const char *csrf, const char *to)
{
    chunk(r, "<article><h1>写短信</h1>");
    form(r, "/sms/preview", "POST", csrf);
    char key[33];
    random_hex(key, 16);
    hidden(r, "key", key);
    chunk(r, "<label>收件号码<input name=to type=tel required value='");
    escaped(r, to);
    chunk(r, "'></label><label>短信正文<textarea name=text rows=5 required></textarea></label>");
    chunk(r, "<p>一次最多 3 段。发送后可在发件箱查看运营商提交结果。</p>");
    save(r, "预览分段");
    chunk(r, "</article>");
}
esp_err_t basic_confirm(httpd_req_t *r, const cJSON *in, const cJSON *preview, const char *csrf)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    chunk(r, "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport "
             "content='width=device-width,initial-scale=1'><title>确认发送</title>");
    chunk(r, style);
    chunk(r, "<header><b>4G</b> 短信网关</header><main><article><h1>确认发送</h1><p>收件号码 · ");
    escaped(r, strval(in, "to"));
    char measure[100];
    snprintf(measure, sizeof(measure), " · %s · 预计计费 %d 段", strval(preview, "encoding"),
             numval(preview, "parts_total"));
    escaped(r, measure);
    chunk(r, "</p><pre>");
    escaped(r, strval(in, "text"));
    chunk(r, "</pre>");
    form(r, "/outbox", "POST", csrf);
    hidden(r, "key", strval(in, "key"));
    hidden(r, "to", strval(in, "to"));
    hidden(r, "text", strval(in, "text"));
    save(r, "确认发送");
    chunk(r, "<p>需修改时请使用浏览器返回键。</p></article></main></html>");
    return httpd_resp_send_chunk(r, NULL, 0);
}
static void messages(httpd_req_t *r, const char *box, const char *csrf)
{
    bool inbox = !strcmp(box, "inbox");
    char id[42], cursor[16];
    q(r, "id", id, sizeof(id));
    q(r, "cursor", cursor, sizeof(cursor));
    chunk(r, "<article><h1>");
    chunk(r, inbox ? "收件箱" : "发件箱");
    chunk(r, "</h1>");
    records_lock();
    cJSON *o = NULL;
    if (*id) {
        int i = record_find(id);
        if (record_kind(i) == (inbox ? GW_IN : GW_OUT)) {
            cJSON *raw = record_get(i);
            if (raw && !flag(raw, "deleted"))
                o = mailbox_public(raw, true, true);
            cJSON_Delete(raw);
        }
    } else
        o = mailbox_page(inbox ? GW_IN : GW_OUT, strtoul(cursor, NULL, 10), 0, 20, "", false, false);
    records_unlock();
    if (*id && o) {
        escaped(r, strval(o, inbox ? "sender" : "to"));
        chunk(r, "<pre>");
        escaped(r, strval(o, "text"));
        chunk(r, "</pre>");
        if (inbox) {
            chunk(r, "<p>运营商时间（UTC） · ");
            escaped(r, *strval(o, "carrier_at") ? strval(o, "carrier_at") : "无有效记录");
            chunk(r, "<br>设备入库时间（UTC） · ");
            time_t t = numval(o, "created");
            char when[24] = "";
            struct tm tm;
            if (t && gmtime_r(&t, &tm)) strftime(when, sizeof(when), "%Y-%m-%dT%H:%M:%SZ", &tm);
            escaped(r, *when ? when : "未校时");
            chunk(r, "</p>");
        }
        if (*strval(o, "raw_pdu")) {
            chunk(r, "<details><summary>查看原始 PDU</summary><pre>");
            escaped(r, strval(o, "raw_pdu"));
            chunk(r, "</pre></details>");
        }
        if (!inbox) {
            escaped(r, status_text(strval(o, "status")));
            chunk(r, "<p>");
            escaped(r, strval(o, "error"));
            chunk(r, "</p>");
        }
        if (inbox) {
            char phone[18];
            if (gw_phone(strval(o, "sender"), phone)) {
                chunk(r, "<a href='/basic?box=compose&amp;to=");
                escaped(r, phone);
                chunk(r, "'>回复短信</a>");
            }
        }
        char path[60];
        snprintf(path, sizeof(path), "/%s/%s", box, id);
        if (inbox) {
            form(r, path, "PATCH", csrf);
            hidden(r, "read", flag(o, "read") ? "false" : "true");
            save(r, flag(o, "read") ? "标为未读" : "标为已读");
        }
        chunk(r, "<details><summary>删除记录</summary>");
        form(r, path, "DELETE", csrf);
        hidden(r, "confirm", "yes");
        save(r, "确认删除本条记录");
        chunk(r, "</details>");
    } else if (*id)
        chunk(r, "<p>记录已删除或不存在。</p>");
    else {
        cJSON *a = cJSON_GetObjectItem(o, "items"), *v = NULL;
        if (!cJSON_GetArraySize(a))
            chunk(r, "<p>暂无短信</p>");
        cJSON_ArrayForEach(v, a)
        {
            chunk(r, "<div class=row><a href='/basic?box=");
            chunk(r, box);
            chunk(r, "&amp;id=");
            escaped(r, strval(v, "id"));
            chunk(r, "'>");
            escaped(r, strval(v, inbox ? "sender" : "to"));
            chunk(r, "</a> · ");
            escaped(r, inbox ? (flag(v, "read") ? "已读" : "未读") : status_text(strval(v, "status")));
            chunk(r, "<br>");
            escaped(r, strval(v, "excerpt"));
            chunk(r, "</div>");
        }
        if (numval(o, "next_cursor")) {
            char link[100];
            snprintf(link, sizeof(link), "<a href='/basic?box=%s&amp;cursor=%d'>下一页</a>", box,
                     numval(o, "next_cursor"));
            chunk(r, link);
        }
    }
    cJSON_Delete(o);
    chunk(r, "</article>");
}
esp_err_t basic_page(httpd_req_t *r, bool ap, const char *notice)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    const char *csrf = ap ? web_setup_nonce() : auth_session(r);
    chunk(r, "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport "
             "content='width=device-width,initial-scale=1'><title>短信网关 · 本机管理</title>");
    chunk(r, style);
    chunk(r, "<header><b>4G</b> 短信网关</header><main>");
    if (notice) {
        chunk(r, "<p class=alert>");
        escaped(r, notice);
        chunk(r, "</p>");
    }
    if (ap)
        views_wifi(r, true, csrf);
    else if (!csrf) {
        chunk(r, "<article><h1>管理员登录</h1>");
        form(r, "/session", "POST", NULL);
        chunk(r, "<label>用户名<input name=username value=admin readonly autocomplete=username></label>"
                 "<label>管理员密码<input name=password type=password required maxlength=128 "
                 "autocomplete=current-password></label>");
        save(r, "登录");
        chunk(r, "</article>");
    } else {
        chunk(r, "<nav><a href='/basic'>概览</a><a href='?box=inbox'>收件箱</a><a "
                 "href='?box=compose'>写短信</a><a href='?box=outbox'>发件箱</a><a "
                 "href='?box=settings'>设置</a></nav>");
        char box[16], to[24];
        q(r, "box", box, sizeof(box));
        q(r, "to", to, sizeof(to));
        if (!strcmp(box, "settings"))
            settings(r, csrf);
        else if (!strcmp(box, "compose"))
            compose(r, csrf, to);
        else if (!strcmp(box, "inbox") || !strcmp(box, "outbox"))
            messages(r, box, csrf);
        else {
            records_lock();
            cJSON *s = mailbox_status();
            records_unlock();
            web_status_diagnostics(s);
            char info[720];
            snprintf(info, sizeof(info),
                     "<article "
                     "class=hero><small>ESP32-C3　/　ML307A</small><h1>设备概览</h1><p>%s</p></"
                     "article><div class=metrics><a href='?box=inbox'>未读来信<strong>%d</strong></a><a "
                     "href='?box=outbox'>排队任务<strong>%d</strong></a><span>等待同步<strong>%d</"
                     "strong></span></div>",
                     flag(s, "sms_tx_ready") ? "蜂窝网络已就绪，可以发送短信。"
                                             : "短信通道待就绪，请检查 SIM 和蜂窝注册。",
                     numval(s, "unread"), numval(s, "queued"), numval(s, "cloud_pending"));
            chunk(r, info);
            chunk(r, "<article><h2>接收与存储</h2><p>");
            escaped(r, strval(s, "rx_description"));
            if (numval(s, "rx_blocked_slots")) {
                chunk(r, " · 待补录原因：");
                escaped(r, strval(s, "rx_slot_description"));
            }
            if (cJSON_HasObjectItem(s, "storage_free_bytes")) {
                snprintf(info, sizeof(info), "<br>文件系统剩余 %d / %d KiB",
                         numval(s, "storage_free_bytes") / 1024, numval(s, "storage_total_bytes") / 1024);
                chunk(r, info);
            }
            if (!strcmp(strval(s, "cloud_transport"), "cellular"))
                chunk(r, "<br>同步网络：蜂窝网络");
            else if (!strcmp(strval(s, "cloud_transport"), "wifi"))
                chunk(r, "<br>同步网络：Wi-Fi");
            if (*strval(s, "cloud_last_error")) {
                chunk(r, "<br>最近一次上报失败：");
                escaped(r, strval(s, "cloud_error_description"));
            }
            chunk(r, "</p></article>");
            cJSON_Delete(s);
        }
        form(r, "/session", "DELETE", csrf);
        save(r, "退出登录");
        chunk(r, "<p><a href='/'>完整管理界面</a></p>");
    }
    chunk(r, "</main></html>");
    return httpd_resp_send_chunk(r, NULL, 0);
}
