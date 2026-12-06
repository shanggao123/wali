#include "platform/local_web.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "eye/eye_manager.h"
#include "eye/eye_player.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ota/ota_manager.h"
#include "platform/web_auth.h"
#include "platform/wifi_network.h"
#include "storage/eye_pack.h"
#include "../../../wali_cloud_client.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace platform {
static const char *TAG = "WaliLocalWeb";
static storage::ResourceStore *resource_store;
static httpd_handle_t server;
static char ap_name[24];
static char ap_password[20];
struct UpdateGuard {
  bool acquired;
  bool keep = false;
  UpdateGuard() : acquired(!wali_cloud::subboard_upgrading.exchange(true)) {}
  ~UpdateGuard() { if (acquired && !keep) wali_cloud::subboard_upgrading.store(false); }
};

static const char kPage[] = R"html(<!doctype html>
<html lang="zh"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>瓦力副板更新</title>
<style>body{font:16px system-ui;max-width:700px;margin:25px auto;padding:0 15px;background:#f5f6fa;color:#18202a}
h1{font-size:1.6em}.card{background:white;padding:20px;margin:18px 0;border-radius:12px}
label{display:block;margin:9px 0}input{max-width:100%}button{padding:10px 16px;margin-top:12px}
small{color:#566}#message{white-space:pre-wrap}</style>
<h1>瓦力副板更新</h1><p>请保持副板供电，更新结束后等待它自动重启。</p>
<p id="status">正在读取当前版本…</p>
<div class="card"><h2>连接外部 Wi-Fi</h2>
<p id="networkStatus">正在读取网络状态…</p>
<p>首次配网后，电脑和副板连接同一个路由器即可升级，不必再连接副板热点。支持 2.4 GHz Wi-Fi；连接失败 30 秒后会开启备用热点。</p>
<label>Wi-Fi 名称：<input id="wifiSsid" maxlength="32" autocomplete="off"></label>
<label>Wi-Fi 密码：<input id="wifiPassword" type="password" maxlength="63" autocomplete="new-password"></label>
<button onclick="saveWifi()">保存 Wi-Fi 并重启</button>
<p>局域网页登录用户名为 wali，密码沿用副板热点密码。此处填写的是路由器密码。</p></div>
<div class="card"><h2>写轮眼旋转与连续变形</h2>
<p>上电自动循环播放写轮眼。红色外圈固定，黑色勾玉持续旋转并逐渐变形。停止后保持当前画面，不切换到其他表情。</p>
<label>阶段顺序：<input id="sequence" value="11,12,13,14,15,16,17" readonly></label>
<p>一勾玉 → 二勾玉 → 三勾玉 → 宇智波鼬 → 宇智波佐助 → 带土 / 卡卡西 → 宇智波止水。</p>
<label>每阶段变形时间（100～5000 毫秒）：<input id="interval" type="number" min="100" max="5000" step="100" value="2400"></label>
<label>旋转速度（0～720 度/秒，0 为不旋转）：<input id="rotation" type="number" min="0" max="720" value="90"></label>
  <label><input id="loop" type="checkbox" checked> 循环播放</label>
<button onclick="playSharingan()">开始 / 应用播放速度</button>
<p>写轮眼模式保持红色外圈不动，仅旋转黑色勾玉并连续变形。素材内置，无需上传资源包。</p>
<button onclick="stopSequence()">暂停 · 保持当前写轮眼</button><p id="playStatus">正在读取播放状态</p></div>
<div class="card" hidden><h2>更新双眼表情图片</h2>
<p>每个编号选择左、右眼各一张 240×240 PNG。可添加 1～20 组。
本次上传会替换先前通过网页上传的整套图片；固件内置的 07～10 号仍可作为回退。</p>
<div id="inputs"></div><button onclick="addPair()">添加一组</button>
<button onclick="uploadEyes()">上传这套图片</button>
<hr><label>或直接选择完整资源包（.weye）：<input id="eyePack" type="file" accept=".weye"></label>
<button onclick="uploadEyePack()">上传完整资源包</button></div>
<div class="card"><h2>更新副板程序</h2>
<p>选择本工程编译出的 <code>esp32cam_round_lcd_test.bin</code> 应用固件。</p>
<input id="firmware" type="file" accept=".bin"><br><button onclick="uploadFirmware()">上传固件并重启</button></div>
<div class="card"><h2>接入云端管理</h2><p>从服务器管理页添加副板，复制设备 ID 与 Token。</p><input id="cloudId" placeholder="设备 ID" maxlength="64"><input id="cloudToken" type="password" placeholder="设备 Token" maxlength="95" autocomplete="new-password"><button onclick="saveCloud()">保存云端身份</button></div>
<p id="message"></p>
<script>
const msg=s=>document.getElementById('message').textContent=s;
async function saveCloud(){try{const r=await fetch('/config/cloud',{method:'POST',headers:{'Content-Type':'application/json','X-Wali-Cloud':'1'},body:JSON.stringify({device_id:document.getElementById('cloudId').value,token:document.getElementById('cloudToken').value})});if(!r.ok)throw Error(await r.text());document.getElementById('cloudToken').value='';msg('云端身份已保存')}catch(e){msg(e.message)}}
let uploading=false;
async function refreshStatus(){try{const r=await fetch('/status',{cache:'no-store'});if(!r.ok)throw Error('读取失败');const s=await r.json();
  const n=s.network;if(n){document.getElementById('networkStatus').textContent=(n.connected?'已连接 '+n.ssid+' · http://'+n.ip+'/':n.configured?'正在连接 '+n.ssid:'尚未配置外部 Wi-Fi')+' · 固定地址 http://'+n.hostname+'.local/';if(!document.getElementById('wifiSsid').value)document.getElementById('wifiSsid').value=n.ssid;}
  document.getElementById('status').textContent=
    `当前固件：${s.app_slot} / ${s.elf_sha}；表情资源版本：${s.eye_generation}；
    可用编号：${s.eyes.join(', ')}`;
  document.getElementById('playStatus').textContent=s.sequence_active?'写轮眼旋转变形 · 阶段 '+(s.sequence_index+1)+' · 变形 '+Math.round(s.morph_progress*100/255)+'% · 已绘制 '+s.rendered_frames+' 帧':'已暂停，保持当前写轮眼';
}catch(e){document.getElementById('status').textContent='状态读取失败；更新重启时请稍候'}}
refreshStatus();setInterval(()=>{if(!uploading)refreshStatus()},1500);
async function playback(path,payload){try{const r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/json','X-Wali-Playback':'1'},body:JSON.stringify(payload)});const body=await r.text();if(!r.ok)throw Error(body);msg(body);await refreshStatus()}catch(e){msg('播放操作失败：'+e.message)}}
function playSequence(){const ids=document.getElementById('sequence').value.trim().split(/[,，\s]+/).map(Number),interval=Number(document.getElementById('interval').value);if(ids.length<1||ids.length>20||ids.some(x=>!Number.isInteger(x)||x<1||x>255)||!Number.isInteger(interval)||interval<100||interval>5000){msg('需要 1～20 个有效编号和 100～5000ms 的整数间隔');return}playback('/play/sequence',{ids,interval_ms:interval,loop:document.getElementById('loop').checked,rotation_dps:Number(document.getElementById('rotation').value)})}
function playSharingan(){document.getElementById('sequence').value='11,12,13,14,15,16,17';const interval=Number(document.getElementById('interval').value),rotation=Number(document.getElementById('rotation').value);if(!Number.isInteger(interval)||interval<100||interval>5000||!Number.isInteger(rotation)||rotation<0||rotation>720){msg('请填写有效的间隔和旋转速度');return}playback('/play/sequence',{ids:[11,12,13,14,15,16,17],interval_ms:interval,loop:document.getElementById('loop').checked,rotation_dps:rotation,morph:true})}
function stopSequence(){playback('/play/stop',{})}
async function saveWifi(){const ssid=document.getElementById('wifiSsid').value,password=document.getElementById('wifiPassword').value,bytes=x=>new TextEncoder().encode(x).length;if(!bytes(ssid)||bytes(ssid)>32||bytes(password)>63||(bytes(password)&&bytes(password)<8)){msg('Wi-Fi 名称最多 32 字节；密码为 8～63 字节，开放网络留空');return}try{const r=await fetch('/config/wifi',{method:'POST',headers:{'Content-Type':'application/json','X-Wali-Network':'1'},body:JSON.stringify({ssid,password})});const text=await r.text();if(!r.ok)throw Error(text);document.getElementById('wifiPassword').value='';msg(text)}catch(e){msg('配网失败：'+e.message)}}
async function uploadEyePack(){const file=document.getElementById('eyePack').files[0];if(!file){msg('请选择 .weye 资源包');return}try{await send('/upload/eyes',file)}catch(e){msg('更新失败：'+e.message)}}
let nextId=7;
function addPair(){
  const host=document.getElementById('inputs');
  if(host.querySelectorAll('.pair').length>=20){msg('最多添加 20 组');return;}
  const row=document.createElement('div');row.className='pair';
  row.innerHTML=`<label>表情编号 (1～255): <input class="number" type="number" min="1" max="255" value="${nextId}"></label>
    <label>左眼 PNG: <input class="left" type="file" accept="image/png"></label>
    <label>右眼 PNG: <input class="right" type="file" accept="image/png"></label>
    <button type="button" onclick="this.parentElement.remove()">删除这组</button><hr>`;
  host.append(row);nextId++;
}
for(let i=0;i<4;i++)addPair();
async function imageBytes(file){
  if(file.type!=='image/png')throw Error(file.name+' 不是 PNG 文件');
  const bitmap=await createImageBitmap(file);
  if(bitmap.width!==240||bitmap.height!==240)throw Error(file.name+' 不是 240×240');
  const canvas=document.createElement('canvas');canvas.width=canvas.height=240;
  const ctx=canvas.getContext('2d',{willReadFrequently:true});ctx.drawImage(bitmap,0,0);bitmap.close();
  const rgba=ctx.getImageData(0,0,240,240).data, out=new Uint8Array(115200);
  for(let p=0,j=0;p<rgba.length;p+=4,j+=2){
    const c=((rgba[p]>>3)<<11)|((rgba[p+1]>>2)<<5)|(rgba[p+2]>>3);
    out[j]=c>>8;out[j+1]=c&255;
  }
  return out;
}
function crc32(bytes){
  let c=0xffffffff;
  for(const b of bytes){c^=b;for(let i=0;i<8;i++)c=(c>>>1)^((c&1)?0xedb88320:0);}
  return (c^0xffffffff)>>>0;
}
async function send(path,data){
  uploading=true;
  try{
  msg('正在上传，请保持页面和副板供电…');
  const r=await fetch(path,{method:'POST',headers:{'Content-Type':'application/octet-stream'},body:data});
  const body=await r.text();if(!r.ok)throw Error(body);
  msg(body+'\n副板将自动重启。');
  }finally{uploading=false}
}
async function uploadEyes(){
  try{
    const rows=[...document.querySelectorAll('#inputs .pair')];
    if(rows.length<1||rows.length>20)throw Error('请选择 1～20 组图片');
    const payload=new Uint8Array(rows.length*230401), used=new Set();
    for(let i=0;i<rows.length;i++){
      const id=Number(rows[i].querySelector('.number').value);
      if(!Number.isInteger(id)||id<1||id>255||used.has(id))
        throw Error('表情编号必须为 1～255 且不能重复');
      used.add(id);
      const left=rows[i].querySelector('.left').files[0];
      const right=rows[i].querySelector('.right').files[0];
      if(!left||!right)throw Error('编号 '+id+' 缺少左眼或右眼图片');
      const offset=i*230401;payload[offset]=id;
      msg('转换 IMAGE_'+id+' ('+(i+1)+'/'+rows.length+')');
      payload.set(await imageBytes(left),offset+1);
      payload.set(await imageBytes(right),offset+1+115200);
    }
    const pack=new Uint8Array(32+payload.length),h=new DataView(pack.buffer);
    h.setUint32(0,0x45594557,true);h.setUint16(4,2,true);h.setUint8(6,rows.length);h.setUint8(7,0);
    h.setUint16(8,240,true);h.setUint16(10,240,true);h.setUint32(12,115200,true);
    h.setUint32(16,payload.length,true);h.setUint32(20,0,true);
    h.setUint32(24,crc32(payload),true);h.setUint32(28,0,true);
    pack.set(payload,32);await send('/upload/eyes',pack);
  }catch(e){msg('更新失败：'+e.message);}
}
async function uploadFirmware(){
  try{
    const file=document.getElementById('firmware').files[0];
    if(!file||!file.name.endsWith('.bin'))throw Error('请选择应用 .bin 文件');
    await send('/upload/firmware',file);
  }catch(e){msg('更新失败：'+e.message);}
}
</script></html>)html";

static bool ReadExactly(httpd_req_t *req, uint8_t *buffer, size_t length) {
  size_t received = 0;
  while (received < length) {
    const int count = httpd_req_recv(
        req, reinterpret_cast<char *>(buffer + received), length - received);
    if (count <= 0)
      return false;
    received += count;
  }
  return true;
}

static void RebootTask(void *) {
  vTaskDelay(pdMS_TO_TICKS(1800));
  esp_restart();
}

static void RespondAndReboot(httpd_req_t *req, const char *message) {
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  httpd_resp_sendstr(req, message);
  xTaskCreate(RebootTask, "update_reboot", 2048, nullptr, 3, nullptr);
}

static bool Authorized(httpd_req_t *req) {
  sockaddr_in local{};
  socklen_t length = sizeof(local);
  const int socket = httpd_req_to_sockfd(req);
  if (getsockname(socket, reinterpret_cast<sockaddr *>(&local), &length) == 0 &&
      local.sin_addr.s_addr == inet_addr("192.168.4.1"))
    return true;
  char authorization[128]{};
  if (httpd_req_get_hdr_value_str(req, "Authorization", authorization,
                                  sizeof(authorization)) == ESP_OK &&
      BasicAuthorization(ap_password) == authorization)
    return true;
  httpd_resp_set_status(req, "401 Unauthorized");
  httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"Wali Eyes\"");
  httpd_resp_sendstr(req, "Log in as wali using the existing hotspot password");
  return false;
}

static esp_err_t RootHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  return httpd_resp_send(req, kPage, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t StatusHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_app_desc_t *description = esp_app_get_description();
  char sha[17]{};
  for (size_t i = 0; i < 8; ++i)
    snprintf(sha + i * 2, sizeof(sha) - i * 2, "%02x",
             description->app_elf_sha256[i]);
  uint8_t eye_ids[eye::kMaxAvailableImages]{};
  const size_t eye_count = eye::ListAvailable(eye_ids, sizeof(eye_ids));
  char eyes[128]{};
  size_t used = 0;
  for (size_t i = 0; i < eye_count; ++i) {
    const int written = snprintf(eyes + used, sizeof(eyes) - used, "%s%u",
                                 i == 0 ? "" : ",", eye_ids[i]);
    if (written < 0 || static_cast<size_t>(written) >= sizeof(eyes) - used)
      break;
    used += written;
  }
  const auto sequence = eye::GetSequenceState();
  char sequence_ids[96]{};
  size_t sequence_used = 0;
  for (size_t i = 0; i < sequence.count; ++i) {
    sequence_used += snprintf(sequence_ids + sequence_used,
                              sizeof(sequence_ids) - sequence_used, "%s%u",
                              i ? "," : "", sequence.ids[i]);
  }
  char json[640];
  snprintf(
      json, sizeof(json),
      "{\"app_slot\":\"%s\",\"elf_sha\":\"%s\",\"eye_generation\":%lu,\"eyes\":"
      "[%s],\"sequence_active\":%s,\"sequence_ids\":[%s],\"sequence_index\":%u,"
      "\"sequence_interval_ms\":%u,\"sequence_loop\":%s,\"rotation_dps\":%u,"
      "\"morph\":%s,\"morph_progress\":%u,\"angle\":%u,\"rendered_frames\":%"
      "lu}",
      running ? running->label : "unknown", sha,
      static_cast<unsigned long>(resource_store->Generation()), eyes,
      sequence.active ? "true" : "false", sequence_ids, sequence.index,
      sequence.interval_ms, sequence.loop ? "true" : "false",
      sequence.rotation_dps, sequence.morph ? "true" : "false",
      sequence.morph_progress, sequence.angle,
      static_cast<unsigned long>(sequence.rendered_frames));
  httpd_resp_set_type(req, "application/json");
  cJSON *root = cJSON_Parse(json);
  if (!root)
    return ESP_FAIL;
  cJSON *network = cJSON_AddObjectToObject(root, "network");
  const auto n = GetNetworkStatus();
  cJSON_AddBoolToObject(network, "configured", n.configured);
  cJSON_AddBoolToObject(network, "connected", n.connected);
  cJSON_AddBoolToObject(network, "recovery_ap", n.recovery_ap);
  cJSON_AddStringToObject(network, "ssid", n.ssid);
  cJSON_AddStringToObject(network, "ip", n.ip);
  cJSON_AddStringToObject(network, "hostname", n.hostname);
  char *encoded = cJSON_PrintUnformatted(root);
  const esp_err_t result =
      encoded ? httpd_resp_sendstr(req, encoded) : ESP_FAIL;
  cJSON_free(encoded);
  cJSON_Delete(root);
  return result;
}

static bool PlaybackHeader(httpd_req_t *req) {
  char marker[4]{};
  return httpd_req_get_hdr_value_str(req, "X-Wali-Playback", marker,
                                     sizeof(marker)) == ESP_OK &&
         strcmp(marker, "1") == 0;
}

static esp_err_t StopSequenceHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  if (!PlaybackHeader(req)) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                        "Use the local playback webpage");
    return ESP_OK;
  }
  char body[33]{};
  if (req->content_len > 32 ||
      (req->content_len > 0 &&
       !ReadExactly(req, reinterpret_cast<uint8_t *>(body),
                    req->content_len))) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Invalid stop request size");
    return ESP_OK;
  }
  eye::StopSequence();
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(req, "已暂停，保持当前写轮眼");
}

static esp_err_t SequenceHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  if (!PlaybackHeader(req)) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                        "Use the local playback webpage");
    return ESP_OK;
  }
  if (req->content_len <= 0 || req->content_len > 512) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid request size");
    return ESP_OK;
  }
  char body[513]{};
  if (!ReadExactly(req, reinterpret_cast<uint8_t *>(body), req->content_len))
    return ESP_FAIL;
  cJSON *root = cJSON_ParseWithOpts(body, nullptr, true);
  const cJSON *ids =
      root ? cJSON_GetObjectItemCaseSensitive(root, "ids") : nullptr;
  const cJSON *interval =
      root ? cJSON_GetObjectItemCaseSensitive(root, "interval_ms") : nullptr;
  const cJSON *loop =
      root ? cJSON_GetObjectItemCaseSensitive(root, "loop") : nullptr;
  const cJSON *rotation =
      root ? cJSON_GetObjectItemCaseSensitive(root, "rotation_dps") : nullptr;
  const bool rotation_valid =
      !rotation ||
      (cJSON_IsNumber(rotation) && std::isfinite(rotation->valuedouble) &&
       rotation->valuedouble >= 0 && rotation->valuedouble <= 720 &&
       std::floor(rotation->valuedouble) == rotation->valuedouble);
  bool valid = rotation_valid && cJSON_IsObject(root) && cJSON_IsArray(ids) &&
               cJSON_GetArraySize(ids) > 0 && cJSON_GetArraySize(ids) <= 20 &&
               cJSON_IsNumber(interval) &&
               std::isfinite(interval->valuedouble) &&
               interval->valuedouble >= 100 && interval->valuedouble <= 5000 &&
               std::floor(interval->valuedouble) == interval->valuedouble &&
               cJSON_IsBool(loop);
  uint8_t values[20]{};
  size_t count = 0;
  if (valid) {
    const cJSON *item;
    cJSON_ArrayForEach(item, ids) {
      if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
          item->valuedouble < 1 || item->valuedouble > 255 ||
          std::floor(item->valuedouble) != item->valuedouble) {
        valid = false;
        break;
      }
      values[count++] = item->valuedouble;
    }
  }
  const bool accepted =
      valid &&
      eye::StartSequence(
          values, count, interval->valueint, cJSON_IsTrue(loop),
          rotation ? rotation->valueint : 0,
          cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "morph")));
  cJSON_Delete(root);
  if (!valid) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Invalid sequence, interval or loop flag");
    return ESP_OK;
  }
  if (!accepted) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Sharingan-only mode accepts image IDs 11 to 17");
    return ESP_OK;
  }
  httpd_resp_set_type(req, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(req, "序列已提交，双眼将按指定顺序播放");
}

static bool CheckHeader(const storage::EyePackHeader &h) {
  return h.magic == storage::kEyePackMagic &&
         h.format == storage::kEyePackFormat && h.pair_count > 0 &&
         h.pair_count <= storage::kEyePackMaxPairs &&
         h.width == storage::kEyePackWidth &&
         h.height == storage::kEyePackHeight &&
         h.bytes_per_eye == storage::kBytesPerEye &&
         h.payload_bytes == h.pair_count * storage::kEyePackRecordBytes;
}

static esp_err_t EyesHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  UpdateGuard guard;
  if (!guard.acquired) { httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Update busy"); return ESP_FAIL; }
  if (req->content_len <
          sizeof(storage::EyePackHeader) + storage::kEyePackRecordBytes ||
      req->content_len >
          sizeof(storage::EyePackHeader) +
              storage::kEyePackMaxPairs * storage::kEyePackRecordBytes) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Resource pack size is wrong");
    return ESP_FAIL;
  }
  storage::EyePackHeader header{};
  if (!ReadExactly(req, reinterpret_cast<uint8_t *>(&header), sizeof(header)) ||
      !CheckHeader(header) ||
      req->content_len != sizeof(header) + header.payload_bytes) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Resource header is invalid");
    return ESP_FAIL;
  }
  const esp_partition_t *target = resource_store->InactivePartition();
  if (target == nullptr ||
      sizeof(header) + header.payload_bytes > target->size) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Resource partition missing");
    return ESP_FAIL;
  }
  const size_t erase_bytes =
      (sizeof(header) + header.payload_bytes + 4095) & ~size_t(4095);
  if (esp_partition_erase_range(target, 0, erase_bytes) != ESP_OK) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Flash erase failed");
    return ESP_FAIL;
  }
  uint8_t chunk[4096];
  uint32_t crc = 0xffffffffu;
  for (size_t offset = 0; offset < header.payload_bytes;) {
    const size_t wanted =
        std::min<size_t>(sizeof(chunk), header.payload_bytes - offset);
    const int count =
        httpd_req_recv(req, reinterpret_cast<char *>(chunk), wanted);
    if (count <= 0 || esp_partition_write(target, sizeof(header) + offset,
                                          chunk, count) != ESP_OK) {
      httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                          "Resource transfer failed");
      return ESP_FAIL;
    }
    crc = storage::Crc32Update(crc, chunk, count);
    offset += count;
  }
  if ((~crc) != header.crc32 || !resource_store->CommitUpload(target, header)) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Resource CRC or flash verification failed");
    return ESP_FAIL;
  }
  ESP_LOGI(TAG, "Eye resources committed to %s", target->label);
  RespondAndReboot(req, "表情图片已校验并保存");
  guard.keep = true;
  return ESP_OK;
}

static esp_err_t FirmwareHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  UpdateGuard guard;
  if (!guard.acquired) { httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Update busy"); return ESP_FAIL; }
  ota::FirmwareUpdate update;
  if (req->content_len < 1024) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Firmware file is too small");
    return ESP_FAIL;
  }
  uint8_t first[sizeof(esp_image_header_t)]{};
  if (!ReadExactly(req, first, sizeof(first)) ||
      first[0] != ESP_IMAGE_HEADER_MAGIC) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Not an ESP32 application image");
    return ESP_FAIL;
  }
  if (!update.Begin(req->content_len)) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "OTA begin failed");
    return ESP_FAIL;
  }
  bool success = update.Write(first, sizeof(first));
  uint8_t chunk[4096];
  for (size_t received = sizeof(first);
       success && received < static_cast<size_t>(req->content_len);) {
    const size_t wanted = std::min(
        sizeof(chunk), static_cast<size_t>(req->content_len) - received);
    const int count =
        httpd_req_recv(req, reinterpret_cast<char *>(chunk), wanted);
    if (count <= 0 || !update.Write(chunk, count)) {
      success = false;
      break;
    }
    received += count;
  }
  if (!success) {
    update.Abort();
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Firmware transfer failed");
    return ESP_FAIL;
  }
  if (!update.Finish()) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Firmware invalid or belongs to another project");
    return ESP_FAIL;
  }
  RespondAndReboot(req, "固件已校验，正在切换启动分区");
  guard.keep = true;
  return ESP_OK;
}

static esp_err_t CloudConfigHandler(httpd_req_t *req) {
  if (!Authorized(req)) return ESP_OK;
  char marker[4]{};
  if (wali_cloud::subboard_upgrading.load() ||
      httpd_req_get_hdr_value_str(req,"X-Wali-Cloud",marker,sizeof(marker))!=ESP_OK || strcmp(marker,"1")!=0 ||
      req->content_len<=0 || req->content_len>256) {
    httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid request or update busy"); return ESP_FAIL;
  }
  char body[257]{};
  if (!ReadExactly(req,reinterpret_cast<uint8_t*>(body),req->content_len)) return ESP_FAIL;
  auto* json=cJSON_Parse(body);
  bool ok=wali_cloud::SaveConfig(wali_cloud::String(json,"device_id").c_str(),wali_cloud::String(json,"token").c_str());
  cJSON_Delete(json);
  if (!ok) {httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid credentials or NVS failure");return ESP_FAIL;}
  httpd_resp_sendstr(req,"云端身份已保存");return ESP_OK;
}

static esp_err_t WifiHandler(httpd_req_t *req) {
  if (!Authorized(req))
    return ESP_OK;
  char marker[4]{};
  if (httpd_req_get_hdr_value_str(req, "X-Wali-Network", marker,
                                  sizeof(marker)) != ESP_OK ||
      strcmp(marker, "1") != 0) {
    httpd_resp_send_err(req, HTTPD_403_FORBIDDEN,
                        "Use the local Wi-Fi configuration page");
    return ESP_OK;
  }
  if (req->content_len <= 0 || req->content_len > 512) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Invalid Wi-Fi request size");
    return ESP_OK;
  }
  char body[513]{};
  if (!ReadExactly(req, reinterpret_cast<uint8_t *>(body), req->content_len))
    return ESP_FAIL;
  cJSON *root = cJSON_ParseWithOpts(body, nullptr, true);
  const cJSON *ssid =
      root ? cJSON_GetObjectItemCaseSensitive(root, "ssid") : nullptr;
  const cJSON *password =
      root ? cJSON_GetObjectItemCaseSensitive(root, "password") : nullptr;
  if (!cJSON_IsString(ssid) || !cJSON_IsString(password) ||
      !ssid->valuestring[0] || strlen(ssid->valuestring) > 32 ||
      strlen(password->valuestring) > 63 ||
      (strlen(password->valuestring) > 0 &&
       strlen(password->valuestring) < 8)) {
    cJSON_Delete(root);
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                        "Invalid SSID or password length");
    return ESP_OK;
  }
  const bool saved = SaveNetwork(ssid->valuestring, password->valuestring);
  cJSON_Delete(root);
  if (!saved) {
    httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                        "Could not save Wi-Fi configuration");
    return ESP_OK;
  }
  const std::string message =
      "Wi-Fi 已保存，正在重启。电脑连接同一路由器后打开 http://" +
      std::string(GetNetworkStatus().hostname) +
      ".local/；登录用户名 wali，密码沿用原副板热点密码。";
  RespondAndReboot(req, message.c_str());
  return ESP_OK;
}

static bool LoadApIdentity() {
  uint8_t mac[6]{};
  if (esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP) != ESP_OK)
    return false;
  snprintf(ap_name, sizeof(ap_name), "Wali-Eyes-%02X%02X%02X", mac[3], mac[4],
           mac[5]);
  nvs_handle_t nvs;
  if (nvs_open("wali_web", NVS_READWRITE, &nvs) != ESP_OK)
    return false;
  size_t size = sizeof(ap_password);
  // v2 rotates the password after an earlier diagnostic log was shared.
  if (nvs_get_str(nvs, "password_v2", ap_password, &size) != ESP_OK) {
    static const char alphabet[] =
        "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789";
    for (size_t i = 0; i < 12; ++i)
      ap_password[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
    ap_password[12] = '\0';
    if (nvs_set_str(nvs, "password_v2", ap_password) != ESP_OK ||
        nvs_commit(nvs) != ESP_OK) {
      nvs_close(nvs);
      return false;
    }
  }
  nvs_close(nvs);
  return true;
}

bool StartLocalWeb(storage::ResourceStore *resources) {
  resource_store = resources;
  if (resource_store == nullptr || !LoadApIdentity())
    return false;
  if (!StartNetwork(ap_name, ap_password))
    return false;
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.stack_size = 12288;
  config.recv_wait_timeout = 30;
  config.send_wait_timeout = 30;
  config.max_uri_handlers = 8;
  if (httpd_start(&server, &config) != ESP_OK)
    return false;
  httpd_uri_t root{};
  root.uri = "/";
  root.method = HTTP_GET;
  root.handler = RootHandler;
  httpd_uri_t status{};
  status.uri = "/status";
  status.method = HTTP_GET;
  status.handler = StatusHandler;
  httpd_uri_t eyes{};
  eyes.uri = "/upload/eyes";
  eyes.method = HTTP_POST;
  eyes.handler = EyesHandler;
  httpd_uri_t firmware{};
  firmware.uri = "/upload/firmware";
  firmware.method = HTTP_POST;
  firmware.handler = FirmwareHandler;
  httpd_uri_t sequence{};
  sequence.uri = "/play/sequence";
  sequence.method = HTTP_POST;
  sequence.handler = SequenceHandler;
  httpd_uri_t stop{};
  stop.uri = "/play/stop";
  stop.method = HTTP_POST;
  stop.handler = StopSequenceHandler;
  httpd_uri_t wifi_config{};
  wifi_config.uri = "/config/wifi";
  wifi_config.method = HTTP_POST;
  wifi_config.handler = WifiHandler;
  httpd_uri_t cloud_config{};
  cloud_config.uri="/config/cloud";cloud_config.method=HTTP_POST;cloud_config.handler=CloudConfigHandler;
  if (httpd_register_uri_handler(server, &cloud_config) != ESP_OK ||
      httpd_register_uri_handler(server, &wifi_config) != ESP_OK ||
      httpd_register_uri_handler(server, &root) != ESP_OK ||
      httpd_register_uri_handler(server, &status) != ESP_OK ||
      httpd_register_uri_handler(server, &eyes) != ESP_OK ||
      httpd_register_uri_handler(server, &firmware) != ESP_OK ||
      httpd_register_uri_handler(server, &sequence) != ESP_OK ||
      httpd_register_uri_handler(server, &stop) != ESP_OK)
    return false;
  ESP_LOGI(TAG, "Web update AP: %s password: %s URL: http://192.168.4.1/",
           ap_name, ap_password);
  return true;
}
} // namespace platform
