"""Compile the real plan validator and actuator with hardware/RTOS fakes."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


class WaliCloudActionTest(unittest.TestCase):
    def test_real_plan_and_actuator_contract(self):
        project = Path(__file__).resolve().parents[2]
        board = project / 'main/boards/wali-main-v1'
        cjson = project / 'managed_components/espressif__cjson/cJSON'
        compiler = shutil.which('g++') or 'D:/software/mingw64/bin/g++.exe'
        if not Path(compiler).exists() and not shutil.which(compiler):
            self.skipTest('Host C++ compiler unavailable')
        implementation = '\n'.join(line for line in (board / 'wali_servo_controller.h').read_text(encoding='utf-8').splitlines()
                                   if not line.startswith('#include'))
        implementation = implementation.replace('private:', 'public:')
        receiver = '\n'.join(line for line in (board / 'wali_cloud_control.h').read_text(encoding='utf-8').splitlines()
                             if not line.startswith('#include') and not line.startswith('#pragma'))
        receiver = receiver.replace('private:', 'public:')
        harness = r'''
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <ctime>
#include <sys/time.h>
#include <stdexcept>
#include <vector>
#include "wali_cloud_action.h"
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define WALI_SERVO_HOLD_TIMEOUT_MS 0
#define WALI_SERVO_BOOT_SELF_TEST 0
#define WALI_SERVO_BOOT_SELF_TEST_STEP_MS 50
#define WALI_SERVO_SDA 8
#define WALI_SERVO_SCL 9
#define WALI_SERVO_I2C_ADDRESS 0
#define pdMS_TO_TICKS(x) (x)
using TickType_t=uint32_t;using nvs_handle_t=int;using esp_err_t=int;using i2c_master_bus_handle_t=void*;using i2c_master_dev_handle_t=void*;
constexpr int ESP_OK=0,ESP_ERR_NOT_FOUND=1,ESP_ERR_TIMEOUT=2,NVS_READONLY=0,NVS_READWRITE=1;
constexpr int I2C_NUM_0=0,I2C_CLK_SRC_DEFAULT=0,I2C_ADDR_BIT_LEN_7=0,pdPASS=1,pdTRUE=1;
struct i2c_master_bus_config_t {int i2c_port,sda_io_num,scl_io_num,clk_source,glitch_ignore_cnt;struct {bool enable_internal_pullup;} flags;};
struct i2c_device_config_t {int dev_addr_length,device_address,scl_speed_hz;};
struct Queue {size_t size;std::vector<unsigned char> bytes;};using QueueHandle_t=Queue*;
TickType_t ticks=10000;std::function<void()> hook;bool fail_write=false;int writes=0,disabled=0;
TickType_t xTaskGetTickCount(){return ticks;}
int64_t esp_timer_get_time(){return int64_t(ticks)*1000;}
void vTaskDelay(TickType_t ms){ticks+=ms;if(hook)hook();}
const char* esp_err_to_name(int){return "mock_error";}
int i2c_new_master_bus(i2c_master_bus_config_t*,void** b){*b=(void*)1;return 0;}
int i2c_master_probe(void*,int,int){return 0;}
int i2c_master_bus_add_device(void*,i2c_device_config_t*,void** d){*d=(void*)1;return 0;}
int i2c_master_bus_rm_device(void*){return 0;}int i2c_del_master_bus(void*){return 0;}
int i2c_master_transmit(void*,const uint8_t* data,size_t,int){++writes;if(data[1]==200)++disabled;return fail_write&&data[1]!=200?1:0;}
int nvs_open(const char*,int,int*){return 1;}int nvs_get_blob(int,const char*,void*,size_t*){return 1;}
int nvs_set_blob(int,const char*,const void*,size_t){return 0;}int nvs_commit(int){return 0;}void nvs_close(int){}
Queue* xQueueCreate(int,size_t size){return new Queue{size,{}};}
void vQueueDelete(Queue* q){delete q;}
int xQueueSend(Queue* q,const void* data,int){if(!q->bytes.empty())return 0;q->bytes.assign((const unsigned char*)data,(const unsigned char*)data+q->size);return 1;}
int xQueueReceive(Queue* q,void* out,int){if(q->bytes.empty())throw std::runtime_error("idle");memcpy(out,q->bytes.data(),q->size);q->bytes.clear();return 1;}
void xQueueReset(Queue* q){q->bytes.clear();}
int xTaskCreate(void(*)(void*),const char*,int,void*,int,void*){return 1;}
'''
        network = r'''
class WebSocket {public:
 std::vector<std::string> sent;
 void SetReceiveBufferSize(int){} void SetHeader(const char*,const char*){}
 template<class T>void OnData(T){} template<class T>void OnDisconnected(T){}
 bool Connect(const char*){return true;}bool IsConnected(){return true;}
 bool Send(const std::string& s){sent.push_back(s);return true;}
};
class NetworkInterface {public:std::unique_ptr<WebSocket>CreateWebSocket(int){return std::make_unique<WebSocket>();}};
class WaliServoWeb {public:WaliServoController* servo;WaliServoController& Controller(){return *servo;}};
class WaliMotorWeb {public:
 bool acquired=false;struct Snapshot {bool busy=false,fault=false,inhibited=false;};
 bool AcquireCloud(){if(acquired)return false;return acquired=true;}
 void ReleaseCloud(){acquired=false;}void Stop(){}Snapshot GetSnapshot(){return {};}
};
constexpr int WALI_NET_OFFLINE=0;
class WaliSubboardLink {public:struct NetworkInfo {bool reported=false;int mode=0;std::string ip;};bool IsOnline(){return false;}NetworkInfo GetNetworkInfo(){return {};}};
class WifiManager {public:static WifiManager& GetInstance(){static WifiManager s;return s;}bool IsConnected(){return true;}};
namespace wali_cloud {
 struct Config {char id[65]{},token[96]{};};bool LoadConfig(Config&){return false;}
 const char* Url(){return "https://example.invalid";}
 std::string String(cJSON* root,const char* key){const char* s=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,key));return s?s:"";}
 std::string Hex(const uint8_t*,size_t){return std::string(64,'0');}
}
struct esp_app_desc_t {uint8_t app_elf_sha256[32]{};};
const esp_app_desc_t* esp_app_get_description(){static esp_app_desc_t a;return &a;}
constexpr int HTTP_METHOD_POST=1;
struct esp_http_client_config_t {const char* url;void* crt_bundle_attach;bool disable_auto_redirect;int timeout_ms;};
void* esp_crt_bundle_attach=nullptr;
void* esp_http_client_init(esp_http_client_config_t*){return nullptr;}
void esp_http_client_set_method(void*,int){}void esp_http_client_set_header(void*,const char*,const char*){}
void esp_http_client_set_post_field(void*,const char*,int){}int esp_http_client_perform(void*){return 0;}
int esp_http_client_get_status_code(void*){return 200;}void esp_http_client_cleanup(void*){}
'''
        cases = r'''
int main(){
  auto channels=kWaliServoChannels;
  for(auto& c:channels){c.minimum=90;c.maximum=100;c.neutral=90;c.step_ms=20;c.calibrated=true;}
  std::string json=R"({"plan":{"steps":[{"targets":[{"channel":4,"angle":95,"ms_per_degree":100},{"channel":6,"angle":96,"ms_per_degree":100}],"hold_ms":100}],"end_behavior":"return_commanded","max_duration_ms":1300}})";
  auto* payload=cJSON_Parse(json.c_str());
  cJSON_AddStringToObject(payload,"calibration_version",WaliCalibrationVersion(WaliCalibrationHash(channels)).c_str());
  WaliActionPlan plan;
  assert(WaliParsePlan(payload,channels,plan));
  auto bad=plan;bad.duration_ms=0;assert(!WaliValidatePlan(bad,channels));
  bad=plan;bad.steps[0].targets[4]=101;assert(!WaliValidatePlan(bad,channels));
  bad=plan;bad.steps[0].intervals[4]=0;assert(!WaliValidatePlan(bad,channels));
  bad=plan;bad.calibration++;assert(!WaliValidatePlan(bad,channels));
  auto changed=channels;changed[4].step_ms++;assert(!WaliValidatePlan(plan,changed));
  auto* targets=cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetObjectItem(payload,"plan"),"steps"),0),"targets");
  cJSON_AddItemToArray(targets,cJSON_Duplicate(cJSON_GetArrayItem(targets,0),true));
  WaliActionPlan rejected;assert(!WaliParsePlan(payload,channels,rejected));cJSON_Delete(payload);
  WaliServoController servo(channels,false);assert(servo.Initialize());
  auto reference=[&](){for(size_t ch=0;ch<9;++ch){servo.known_[ch]=servo.active_[ch]=true;servo.angles_[ch]=90;}servo.faulted_=false;servo.inhibited_=false;servo.stop_requested_=false;servo.busy_=false;};
  auto run=[&](){try{servo.Run();}catch(const std::runtime_error&){};};
  assert(!servo.RequestCloudPlan(plan)); // No automatic positioning from a cloud command.
  reference();servo.CloudHeartbeat();hook=[&](){servo.CloudHeartbeat();};
  assert(servo.RequestCloudPlan(plan));assert(!servo.RequestMove(4,95,100));assert(!servo.RequestConfigure(4,channels[4]));
  int before=ticks;run();assert(servo.GetSnapshot().cloud_state==WaliServoController::CloudState::Completed);
  assert(servo.angles_[4]==90&&servo.angles_[6]==90);assert(ticks-before<1500);assert(!servo.CloudActive());
  reference();servo.CloudHeartbeat();assert(servo.RequestCloudPlan(plan));servo.RequestStop();before=writes;run();
  assert(servo.GetSnapshot().cloud_state==WaliServoController::CloudState::Cancelled);assert(writes-before==9);assert(!servo.known_[4]);
  reference();servo.CloudHeartbeat();assert(servo.RequestCloudPlan(plan));fail_write=true;run();fail_write=false;
  assert(servo.GetSnapshot().cloud_state==WaliServoController::CloudState::Failed);assert(!servo.known_[4]);
  // A valid longer plan is cancelled locally when the cloud stops sending heartbeats.
  reference();auto longer=plan;longer.end=WaliActionPlan::End::Hold;longer.steps[0].intervals[4]=longer.steps[0].intervals[6]=500;longer.duration_ms=5100;
  assert(WaliValidatePlan(longer,channels));servo.CloudHeartbeat();assert(servo.RequestCloudPlan(longer));hook={};run();
  assert(servo.GetSnapshot().cloud_state==WaliServoController::CloudState::Cancelled);assert(!servo.CloudActive());
  // Exercise the actual cloud receiver against a fake transport and real actuator.
  reference();servo.CloudHeartbeat();hook=[&](){servo.CloudHeartbeat();};
  WaliCloudControl cloud;WaliMotorWeb motor;cloud.servo_=&servo;cloud.motor_=&motor;
  cloud.socket_=std::make_unique<WebSocket>();cloud.upgrading_=[](){return false;};
  cloud.online_=true;cloud.telemetry_ready_=true;strcpy(cloud.config_.id,"one");
  cloud.Process(R"({"type":"control.hello","schema_version":1,"session_id":"session_1"})");
  assert(cloud.Session()=="session_1");
  assert(WaliCloudControl::Timestamp("2026-10-25T00:00:00+00:00")==1792886400);
  assert(!WaliCloudControl::Timestamp("2026-02-30T00:00:00+00:00"));
  auto timestamp=[](time_t stamp){char out[40];strftime(out,sizeof(out),"%Y-%m-%dT%H:%M:%S+00:00",gmtime(&stamp));return std::string(out);};
  auto* command=cJSON_CreateObject();
  cJSON_AddStringToObject(command,"type","action.execute");cJSON_AddNumberToObject(command,"schema_version",1);
  cJSON_AddStringToObject(command,"command_id","voice_1");cJSON_AddStringToObject(command,"device_id","one");
  cJSON_AddStringToObject(command,"robot_id","robot_1");cJSON_AddStringToObject(command,"session_id","session_1");
  cJSON_AddStringToObject(command,"created_at",timestamp(time(nullptr)).c_str());
  cJSON_AddStringToObject(command,"expires_at",timestamp(time(nullptr)+3).c_str());
  auto* p=cJSON_Parse(json.c_str());cJSON_AddStringToObject(p,"calibration_version",WaliCalibrationVersion(WaliCalibrationHash(channels)).c_str());cJSON_AddItemToObject(command,"payload",p);
  char* encoded=cJSON_PrintUnformatted(command);cloud.Process(encoded);assert(cloud.active_&&cloud.active_->state=="accepted");
  cloud.Process(encoded);assert(cloud.active_->state=="accepted");run();cloud.Poll();
  assert(!cloud.active_&&!motor.acquired);assert(cloud.history_[0].state=="completed");before=writes;
  cloud.Process(encoded);assert(!cloud.active_&&writes==before); // Retransmission never moves again.
  cJSON_free(encoded);
  cJSON_SetValuestring(cJSON_GetObjectItem(command,"command_id"),"expired");
  cJSON_SetValuestring(cJSON_GetObjectItem(command,"expires_at"),"2020-01-01T00:00:01+00:00");
  encoded=cJSON_PrintUnformatted(command);cloud.Process(encoded);cJSON_free(encoded);
  assert(cloud.history_[1].state=="rejected"&&writes==before);
  cJSON_SetValuestring(cJSON_GetObjectItem(command,"session_id"),"old_session");
  encoded=cJSON_PrintUnformatted(command);cloud.Process(encoded);cJSON_free(encoded);
  assert(!cloud.online_&&writes==before);cJSON_Delete(command);
  delete servo.queue_;
}
'''
        with tempfile.TemporaryDirectory(prefix='wali-action-', ignore_cleanup_errors=True) as folder:
            source = Path(folder) / 'test.cc'
            exe = Path(folder) / ('test.exe' if os.name == 'nt' else 'test')
            source.write_text(harness + implementation + network + receiver + cases, encoding='utf-8')
            result = subprocess.run([compiler, '-std=c++17', '-I' + str(board), '-I' + str(cjson),
                                     str(source), str(cjson / 'cJSON.c'), '-o', str(exe)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15)
            for _ in range(20):
                try:
                    exe.unlink(missing_ok=True)
                    break
                except PermissionError:
                    time.sleep(.05)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == '__main__':
    unittest.main()
