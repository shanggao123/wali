"""Check resource integrity and PIN-authorized reboot admission without hardware."""
import importlib.util
import json
import struct
import sys
import unittest
from pathlib import Path

import test_ota_upgrade as host_compile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import wali_wake_assets as installer
import build


def image(files):
    table, payload = bytearray(), bytearray()
    for name, value in files.items():
        table.extend(struct.pack("<32sIIHH", name.encode(), len(value), len(payload), 0, 0))
        payload.extend(b"ZZ" + value)
    body = table + payload
    return struct.pack("<III", len(files), sum(body) & 0xFFFF, len(body)) + body


class WakeAssetsTests(unittest.TestCase):
    def test_custom_phrase_build_parameters(self):
        _, options, required = build._wake_word_sdkconfig_options("custom:ni hao wa li:你好瓦力", "esp32s3")
        merged = build._merge_sdkconfig_options([], options)
        self.assertIn('CONFIG_CUSTOM_WAKE_WORD="ni hao wa li"', merged)
        self.assertIn('CONFIG_CUSTOM_WAKE_WORD_DISPLAY="你好瓦力"', merged)
        self.assertIn("CONFIG_USE_CUSTOM_WAKE_WORD=y", merged)
        self.assertIn("CONFIG_SR_WN_WN9_NIHAOXIAOZHI_TTS=n", merged)
        self.assertIn("CONFIG_SR_MN_CN_MULTINET7_QUANT", required)
        for invalid in ["custom:ni hao", "custom:ni hao:bad\ntext", "custom:ni_hao:hello", "custom:ni hao:"]:
            with self.assertRaises(ValueError):
                build._wake_word_sdkconfig_options(invalid, "esp32s3")
        with self.assertRaises(ValueError):
            build._wake_word_sdkconfig_options("custom:ni hao:hello", "esp32c3")

    def test_integrity_and_model_presence(self):
        index = {"srmodels": "srmodels.bin", "multinet_model": {
            "commands": [{"command": "ni hao wa li", "text": "你好瓦力", "action": "wake"}]}}
        data = image({"index.json": json.dumps(index).encode(), "srmodels.bin": b"model"})
        self.assertEqual(installer.validate_assets(data)[1], index)
        broken = bytearray(data)
        broken[-1] ^= 1
        with self.assertRaisesRegex(ValueError, "checksum"):
            installer.validate_assets(broken)
        with self.assertRaisesRegex(ValueError, "missing speech"):
            installer.validate_assets(image({"index.json": json.dumps(index).encode()}))

    def test_out_of_bounds_file_is_rejected_even_with_valid_checksum(self):
        data = bytearray(image({"index.json": b"{}"}))
        struct.pack_into("<I", data, 12 + 36, len(data))
        struct.pack_into("<I", data, 4, sum(data[12:]) & 0xFFFF)
        with self.assertRaisesRegex(ValueError, "invalid or duplicate"):
            installer.validate_assets(data)

    def test_production_update_handler(self):
        source = (ROOT / "main/boards/wali-main-v1/wali_lan_ota.h").read_text(encoding="utf-8")
        begin = source.index("    static esp_err_t AssetsUpdate(")
        method = source[begin:source.index("    static esp_err_t CloudConfig(", begin)]
        cjson = (ROOT / "managed_components/espressif__cjson/cJSON/cJSON.c").as_posix()
        harness = r'''
#include <atomic>
#include <cassert>
#include <cstring>
#include <functional>
#include <string>
#include <algorithm>
'''+f'#include "{cjson}"\n'+r'''
#define WALI_ENABLE_MOTOR_WEB 1
#define WALI_ENABLE_SERVO_WEB 1
using esp_err_t=int; using nvs_handle_t=int;
constexpr int ESP_OK=0,NVS_READWRITE=1,kDeviceStateIdle=1;
int nvs_error=0,commits=0;std::string saved_url;
int nvs_open(const char*,int,int* h){*h=1;return nvs_error;}
int nvs_set_str(int,const char*,const char* v){saved_url=v;return nvs_error;}
int nvs_commit(int){++commits;return nvs_error;}
void nvs_close(int){}
struct httpd_req_t { void* user_ctx; int content_len; std::string body; bool pin=true,partial=false; };
int httpd_req_get_hdr_value_str(httpd_req_t* r,const char*,char* out,size_t){strcpy(out,"123456");return r->pin?0:1;}
int httpd_req_recv(httpd_req_t* r,char* out,int size){if(r->partial)return -1;memcpy(out,r->body.data(),size);return size;}
struct Web {int restored=0;void FinishUpgrade(){++restored;}};
struct Application {
 int state=kDeviceStateIdle,reboots=0;std::function<void()> job;
 static Application& GetInstance(){static Application app;return app;}
 int GetDeviceState(){return state;}
 void Schedule(std::function<void()> fn){job=fn;}
 void Reboot(){++reboots;}
};
struct WaliLanOta {
 bool pin_valid=true,stop_ok=true;int stopped=0,consumed=0;
 std::atomic<bool> upgrade_started_{false}; Web motor,servo;
 Web* motor_web_=&motor;Web* servo_web_=&servo;
 bool CheckPin(const char*){return pin_valid;}
 void ConsumePin(){++consumed;pin_valid=false;}
 bool StopServosForUpgrade(){++stopped;return stop_ok;}
 static int Reply(httpd_req_t*,const char* code,const char*){return std::stoi(code);}
'''+method+r'''
};
int main(){
 WaliLanOta ota;auto& app=Application::GetInstance();
 auto call=[&](std::string body){httpd_req_t r{&ota,int(body.size()),body};return WaliLanOta::AssetsUpdate(&r);};
 ota.pin_valid=false;assert(call("{} ")==403);assert(ota.stopped==0);
 ota.pin_valid=true;
 assert(call("{}")==400);assert(call("{\"url\":\"https://pc/x\"}")==400);
 assert(call("{\"url\":\"http://pc/x\"} trailing")==400);
 assert(call("{\"url\":\"http://u@pc/x\"}")==400);
 assert(call("{\"url\":\"http://pc/ bad\"}")==400);
 app.state=2;assert(call("{\"url\":\"http://pc/x\"}")==409);app.state=kDeviceStateIdle;
 ota.upgrade_started_=true;assert(call("{\"url\":\"http://pc/x\"}")==409);ota.upgrade_started_=false;
 ota.stop_ok=false;assert(call("{\"url\":\"http://pc/x\"}")==409);assert(!ota.upgrade_started_);
 ota.stop_ok=true;nvs_error=1;
 assert(call("{\"url\":\"http://pc/x\"}")==500);assert(!ota.upgrade_started_);
 assert(ota.motor.restored==1&&ota.servo.restored==1&&ota.consumed==0&&!app.job);
 nvs_error=0;assert(call("{\"url\":\"http://pc/x\"}")==202);
 assert(saved_url=="http://pc/x"&&commits==1&&ota.consumed==1&&ota.upgrade_started_);
 assert(app.reboots==0);app.job();assert(app.reboots==1);
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, harness)


if __name__ == "__main__":
    unittest.main()
