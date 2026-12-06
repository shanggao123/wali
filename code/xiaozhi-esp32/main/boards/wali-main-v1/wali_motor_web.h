#pragma once
#include <esp_http_server.h>
#include <cJSON.h>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstring>
#include <functional>
#include "wali_motor_controller.h"

static constexpr char kWaliMotorPage[] =
    R"html(<!doctype html><html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>瓦力 · PWM 调试</title><style>body{font:16px system-ui;background:#f2f6f7;color:#20383e;max-width:660px;margin:26px auto;padding:16px}section{background:white;padding:22px;border:1px solid #dae5e8;border-radius:16px;margin:16px 0}h1{font-size:25px}h2{font-size:19px}button,input,select{font:inherit;padding:10px;border:1px solid #b2c7cc;border-radius:8px;margin:5px 0}input[type=range]{width:100%;padding:0;accent-color:#087e82}input[type=number]{width:95px}button{background:#eaf4f4;color:#17676b;cursor:pointer}label{display:block;margin-top:12px}.row{display:flex;gap:12px;align-items:center;justify-content:space-between}#stop{width:100%;background:#b83043;color:white;font-weight:bold;padding:15px}#state,#message{white-space:pre-wrap;line-height:1.7}small{color:#587079}a{color:#13777d}.value{font-size:28px;font-weight:650}</style>
<a href="/">← 维护首页</a><h1>双路电机 PWM 调试</h1><p>初始输出为 0。架空驱动轮后调整滑块或输入数值，立即发送到主板。</p>
<section><div class="row"><h2>A 路</h2><span class="value" id="valueA">0%</span></div><input id="rangeA" aria-label="A 路 PWM" type="range" min="0" max="100" value="0"><div class="row"><label>PWM % <input id="numberA" type="number" min="0" max="100" step="1" value="0"></label><label>方向 <select id="dirA"><option value="1">方向 1</option><option value="-1">方向 2</option></select></label></div></section>
<section><div class="row"><h2>B 路</h2><span class="value" id="valueB">0%</span></div><input id="rangeB" aria-label="B 路 PWM" type="range" min="0" max="100" value="0"><div class="row"><label>PWM % <input id="numberB" type="number" min="0" max="100" step="1" value="0"></label><label>方向 <select id="dirB"><option value="1">方向 1</option><option value="-1">方向 2</option></select></label></div></section>
<button id="stop">两路归零 · 释放控制权</button><section><p id="state">正在读取主板状态…</p><p id="message" role="status"></p><small>同一时间仅一个页面控制。其他页面可点击停止释放控制权。网页每 200ms 发送当前值，超过 2 秒无更新则归零；控制页关闭、隐藏、断网或升级也停止，闲置页面不影响输出。换向先置零 100ms。数值表示 PWM，不是实际轮速。</small></section>
<script>'use strict';const $=id=>document.getElementById(id),clientId=1+Math.floor(Math.random()*2147483646);let live=false,sending=false,generation=null,controlEpoch=0;
function reset(){live=false;for(const c of ['A','B']){$('range'+c).value=$('number'+c).value=0;$('value'+c).textContent='0%'}}
function paint(s){if(generation!==null&&generation!==s.generation)reset();generation=s.generation;const other=!!s.owner&&s.owner!==clientId;$('state').textContent=(s.fault?'输出故障，请检查后重启':s.inhibited?'升级中，输出已停用':!s.ready?'控制器未就绪':other?'另一个页面正在控制，点击停止可释放控制权':s.busy?'本页正在控制':'输出为零，可调节')+'\n主板已设置：A '+s.a+'% · B '+s.b+'%';for(const c of ['A','B'])for(const kind of ['range','number','dir'])$(kind+c).disabled=other||s.fault||s.inhibited||!s.ready;if(other||s.fault||s.inhibited||!s.ready)reset()}
function payload(){const values=['A','B'].map(c=>Number($('number'+c).value));if(generation===null)throw Error('请等待主板状态就绪');if(!values.every(v=>Number.isInteger(v)&&v>=0&&v<=100))throw Error('PWM 必须是 0～100 的整数');return{action:'set',a:values[0]*Number($('dirA').value),b:values[1]*Number($('dirB').value),generation}}
async function post(p,keepalive=false){const r=await fetch('/wali/motor/action',{method:'POST',headers:{'Content-Type':'application/json','X-Wali-Motor':'1'},body:JSON.stringify({...p,client_id:clientId}),keepalive,signal:keepalive?undefined:AbortSignal.timeout(4000)});const data=await r.json();if(!r.ok)throw Error(data.error||'请求失败');return data}
async function send(){if(sending||!live||document.hidden)return;const epoch=controlEpoch;sending=true;try{const s=await post(payload());if(epoch!==controlEpoch)return;paint(s);$('message').textContent=live?'实时发送中':'数值已归零'}catch(e){if(epoch!==controlEpoch)return;reset();$('message').textContent='发送失败，已将网页数值归零：'+(e.name==='TimeoutError'?'网络响应超时，请重新设置 PWM':e.message)}finally{sending=false}}
function stop(force=true){const active=live||sending;++controlEpoch;reset();generation=null;if(!force&&!active)return;$('message').textContent='已请求两路归零';post({action:'stop',force},true).then(()=>refresh()).catch(()=>{$('message').textContent='连接中断；主板将在更新超时后归零'})}
for(const c of ['A','B']){for(const kind of ['range','number']){$(kind+c).oninput=()=>{const value=Number($(kind+c).value);if(!Number.isInteger(value)||value<0||value>100)return;$('range'+c).value=$('number'+c).value=value;$('value'+c).textContent=value+'%';live=true;send()}}$('dir'+c).onchange=()=>{live=true;send()}}
$('stop').onclick=()=>stop(true);window.addEventListener('pagehide',()=>stop(false));document.addEventListener('visibilitychange',()=>{if(document.hidden)stop(false)});setInterval(send,200);
async function refresh(){const epoch=controlEpoch;try{const r=await fetch('/wali/motor/status',{cache:'no-store',signal:AbortSignal.timeout(4000)});if(!r.ok)throw Error('状态读取失败');const s=await r.json();if(epoch===controlEpoch)paint(s)}catch(e){if(epoch!==controlEpoch)return;reset();$('state').textContent='主板连接中断；网页数值已归零'}}refresh();setInterval(()=>{if(!live&&!sending&&!document.hidden)refresh()},600);
</script></html>)html";

class WaliMotorWeb {
public:
    void SetActivityCallback(std::function<void()> callback) {
        activity_callback_ = std::move(callback);
    }
    bool LowLatencyActive() const {
        const auto last = last_activity_us_.load();
        return last > 0 && esp_timer_get_time() - last < 10000000;
    }
    void Initialize() { controller_.Initialize(); }
    void SetConnected(bool value) { controller_.SetConnected(value); }
    void Stop() { controller_.Stop(); }
    bool AcquireCloud() { return controller_.AcquireCloud(); }
    void ReleaseCloud() { controller_.ReleaseCloud(); }
    auto GetSnapshot() { return controller_.GetSnapshot(); }
    bool PrepareForUpgrade() { return controller_.PrepareForUpgrade(); }
    void FinishUpgrade() { controller_.SetInhibited(false); }
    bool Register(httpd_handle_t server, std::atomic<bool>* upgrading) {
        upgrading_ = upgrading;
        const httpd_uri_t page{
            .uri = "/motor", .method = HTTP_GET, .handler = Page, .user_ctx = this};
        const httpd_uri_t status{
            .uri = "/wali/motor/status", .method = HTTP_GET, .handler = Status, .user_ctx = this};
        const httpd_uri_t action{
            .uri = "/wali/motor/action", .method = HTTP_POST, .handler = Action, .user_ctx = this};
        return httpd_register_uri_handler(server, &page) == ESP_OK &&
               httpd_register_uri_handler(server, &status) == ESP_OK &&
               httpd_register_uri_handler(server, &action) == ESP_OK;
    }

private:
    WaliMotorController controller_;
    std::atomic<bool>* upgrading_ = nullptr;
    std::atomic<int64_t> last_activity_us_{0};
    std::function<void()> activity_callback_;
    void Touch() {
        const auto now = esp_timer_get_time();
        const auto previous = last_activity_us_.exchange(now);
        if ((previous == 0 || now - previous >= 10000000) && activity_callback_)
            activity_callback_();
    }
    static esp_err_t Reply(httpd_req_t* req, const char* status, const char* json) {
        httpd_resp_set_status(req, status);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_sendstr(req, json);
    }
    static esp_err_t Page(httpd_req_t* req) {
        static_cast<WaliMotorWeb*>(req->user_ctx)->Touch();
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_sendstr(req, kWaliMotorPage);
    }
    static esp_err_t Status(httpd_req_t* req) {
        static_cast<WaliMotorWeb*>(req->user_ctx)->Touch();
        return SendStatus(req, "200 OK");
    }
    static esp_err_t SendStatus(httpd_req_t* req, const char* response_status) {
        const auto s = static_cast<WaliMotorWeb*>(req->user_ctx)->GetSnapshot();
        char json[512];
        snprintf(json, sizeof(json),
                 "{\"ready\":%s,\"busy\":%s,\"fault\":%s,\"inhibited\":%s,\"a\":%d,\"b\":%d,"
                 "\"target_a\":%d,\"target_b\":%d,\"generation\":%lu,\"owner\":%lu,\"last_reject\":"
                 "\"%s\"}",
                 s.ready ? "true" : "false", s.busy ? "true" : "false", s.fault ? "true" : "false",
                 s.inhibited ? "true" : "false", s.a, s.b, s.target_a, s.target_b,
                 static_cast<unsigned long>(s.generation), static_cast<unsigned long>(s.owner),
                 s.rejection);
        return Reply(req, response_status, json);
    }
    static bool Integer(cJSON* root, const char* name, int& value, int minimum = -100,
                        int maximum = 100) {
        auto* item = cJSON_GetObjectItemCaseSensitive(root, name);
        if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
            std::floor(item->valuedouble) != item->valuedouble || item->valuedouble < minimum ||
            item->valuedouble > maximum)
            return false;
        value = int(item->valuedouble);
        return true;
    }
    static esp_err_t Action(httpd_req_t* req) {
        auto* self = static_cast<WaliMotorWeb*>(req->user_ctx);
        char marker[4]{};
        if (httpd_req_get_hdr_value_str(req, "X-Wali-Motor", marker, sizeof(marker)) != ESP_OK ||
            strcmp(marker, "1") != 0)
            return Reply(req, "403 Forbidden", "{\"error\":\"请使用本机电机调试页\"}");
        self->Touch();
        if (req->content_len <= 0 || req->content_len > 256)
            return Reply(req, "400 Bad Request", "{\"error\":\"请求大小无效\"}");
        char body[257]{};
        int offset = 0;
        while (offset < req->content_len) {
            const int n = httpd_req_recv(req, body + offset, req->content_len - offset);
            if (n <= 0)
                return ESP_FAIL;
            offset += n;
        }
        auto* root = cJSON_ParseWithOpts(body, nullptr, true);
        const char* action =
            cJSON_IsObject(root)
                ? cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "action"))
                : nullptr;
        bool valid = false, accepted = false;
        int client = 0;
        if (!Integer(root, "client_id", client, 1, INT_MAX)) {
            cJSON_Delete(root);
            return Reply(req, "400 Bad Request",
                         "{\"error\":\"页面版本已更新，请关闭旧页面并重新打开\"}");
        }
        if (action && strcmp(action, "stop") == 0) {
            self->controller_.StopForClient(
                client, cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "force")));
            valid = accepted = true;
        } else if (self->upgrading_ && self->upgrading_->load()) {
            cJSON_Delete(root);
            return Reply(req, "409 Conflict", "{\"error\":\"升级中，电机停用\"}");
        } else if (action && strcmp(action, "set") == 0) {
            int a, b, generation;
            valid = Integer(root, "a", a) && Integer(root, "b", b) &&
                    Integer(root, "generation", generation, 1, INT_MAX);
            if (valid)
                accepted = self->controller_.SetPwm(a, b, generation, client);
        }
        cJSON_Delete(root);
        if (!valid)
            return Reply(req, "400 Bad Request", "{\"error\":\"a、b 必须为 -100～100 的整数\"}");
        if (!accepted) {
            const auto state = self->GetSnapshot();
            const char* code = state.rejection;
            const char* message = strcmp(code, "control_expired") == 0
                                      ? "控制状态已过期，数值已归零，请重新调节"
                                  : strcmp(code, "other_controller") == 0
                                      ? "另一个页面正在控制，请先点击停止释放控制权"
                                  : strcmp(code, "not_ready") == 0    ? "电机控制器未就绪"
                                  : strcmp(code, "driver_fault") == 0 ? "电机输出故障，请检查后重启"
                                  : strcmp(code, "disconnected") == 0 ? "主板网络已断开"
                                  : strcmp(code, "upgrading") == 0    ? "升级中，电机停用"
                                                                      : "PWM 参数无效";
            char error[320];
            snprintf(error, sizeof(error), "{\"error\":\"%s\",\"code\":\"%s\"}", message, code);
            ESP_LOGW("WaliMotorWeb", "Rejected: %s client=%d generation=%lu owner=%lu", code,
                     client, static_cast<unsigned long>(state.generation),
                     static_cast<unsigned long>(state.owner));
            return Reply(req, "409 Conflict", error);
        }
        return SendStatus(req, "202 Accepted");
    }
};
