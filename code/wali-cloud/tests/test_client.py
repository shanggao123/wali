"""Compile the real shared client with SDK/transport fakes; never touches a device."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest


class ClientSafetyTest(unittest.TestCase):
    def test_download_and_boot_confirmation(self):
        root = Path(__file__).resolve().parents[2]
        header = root / "wali_cloud_client.h"
        cjson = root / "esp32cam_round_lcd_test/managed_components/espressif__cjson/cJSON"
        compiler = shutil.which("g++") or ("D:/software/mingw64/bin/g++.exe" if Path("D:/software/mingw64/bin/g++.exe").exists() else None)
        if not compiler or not header.exists() or not cjson.exists():
            self.skipTest("Requires local firmware source and host C++ compiler")
        implementation = '\n'.join(line for line in header.read_text(encoding="utf-8").splitlines()
                                   if not line.startswith('#include') and not line.startswith('#pragma'))
        implementation = implementation.replace('private:', 'public:')
        harness = r'''
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <ctime>
#include <functional>
#include <string>
#include <cstdio>
#include <cassert>
#include <vector>
#include "cJSON.h"
using esp_err_t=int;using nvs_handle_t=int;using esp_ota_handle_t=int;using esp_ota_img_states_t=int;
constexpr int ESP_OK=0,ESP_ERR_NVS_NOT_FOUND=1,NVS_READWRITE=1,NVS_READONLY=0,ESP_OTA_IMG_VALID=2;
constexpr int HTTP_METHOD_POST=1,SNTP_OPMODE_POLL=0,pdPASS=1,PSA_SUCCESS=0,PSA_ALG_SHA_256=1;
#define pdMS_TO_TICKS(x) (x)
#define IPSTR "%u.%u.%u.%u"
#define IP2STR(x) 0u,0u,0u,0u
struct esp_app_desc_t {char version[32]{},project_name[32]{};uint8_t app_elf_sha256[32]{};};
struct esp_partition_t {size_t size=0x300000;};
struct esp_netif_ip_info_t {int ip;};
esp_partition_t partition;esp_app_desc_t description;
int64_t timer=3000000;bool selected=false,ended=false,abort_called=false;
int status=200;bool write_ok=true,end_ok=true,connect_ok=true,persist_ok=true,cut=false;
int ota_state=ESP_OTA_IMG_VALID;std::string reply="{}",firmware;
struct HTTP {std::string bytes;size_t pos=0;bool image=false;};
using esp_http_client_handle_t=HTTP*;
struct esp_http_client_config_t {const char* url;int timeout_ms;void* crt_bundle_attach;bool disable_auto_redirect;int buffer_size;};
void* esp_crt_bundle_attach=nullptr;
HTTP* esp_http_client_init(esp_http_client_config_t* c){auto* h=new HTTP;h->image=std::string(c->url).find("/firmwares/")!=std::string::npos;h->bytes=h->image?firmware:reply;return h;}
int esp_http_client_set_header(HTTP*,const char*,const char*){return 0;}
int esp_http_client_set_method(HTTP*,int){return 0;}
int esp_http_client_set_post_field(HTTP*,const char*,int){return 0;}
int esp_http_client_open(HTTP* h,int){return h->image&&!connect_ok?-1:0;}
int esp_http_client_write(HTTP*,const char*,int size){return size;}
int esp_http_client_fetch_headers(HTTP* h){return h->bytes.size();}
int esp_http_client_get_status_code(HTTP* h){return h->image?status:200;}
int esp_http_client_read(HTTP* h,char* out,int wanted){if(h->image&&cut&&h->pos>500)return 0;size_t n=std::min<size_t>({static_cast<size_t>(wanted),h->bytes.size()-h->pos,97});memcpy(out,h->bytes.data()+h->pos,n);h->pos+=n;timer+=100000;return n;}
int esp_http_client_cleanup(HTTP* h){delete h;return 0;}
const esp_partition_t* esp_ota_get_next_update_partition(void*){return &partition;}
const esp_partition_t* esp_ota_get_running_partition(){return &partition;}
int esp_ota_begin(const esp_partition_t*,int,int* handle){*handle=1;return 0;}
int esp_ota_write(int,const uint8_t*,int){return write_ok?0:-1;}
int esp_ota_abort(int){abort_called=true;return 0;}
int esp_ota_end(int){ended=true;return end_ok?0:-1;}
int esp_ota_set_boot_partition(const esp_partition_t*){selected=true;return 0;}
int esp_ota_get_partition_description(const esp_partition_t*,esp_app_desc_t* app){*app=description;return 0;}
int esp_ota_get_state_partition(const esp_partition_t*,int* state){*state=ota_state;return 0;}
const esp_app_desc_t* esp_app_get_description(){return &description;}
int64_t esp_timer_get_time(){return timer;}
void esp_restart(){}
int nvs_open(const char*,int,int* n){*n=1;return 0;}
int nvs_set_blob(int,const char*,const void*,size_t){return persist_ok?0:-1;}
int nvs_get_blob(int,const char*,void*,size_t*){return 1;}
int nvs_commit(int){return persist_ok?0:-1;}
void nvs_close(int){}
int nvs_erase_key(int,const char*){return 0;}
int xTaskCreate(void(*)(void*),const char*,int,void*,int,void*){return pdPASS;}
void vTaskDelay(int ms){timer+=ms*1000;}
bool esp_sntp_enabled(){return true;}
void esp_sntp_setoperatingmode(int){}
void esp_sntp_setservername(int,const char*){}
void esp_sntp_init(){}
void* esp_netif_get_handle_from_ifkey(const char*){return nullptr;}
int esp_netif_get_ip_info(void*,esp_netif_ip_info_t*){return 0;}
struct psa_hash_operation_t {int x;};
#define PSA_HASH_OPERATION_INIT {0}
int psa_hash_setup(psa_hash_operation_t*,int){return 0;}
int psa_hash_update(psa_hash_operation_t*,uint8_t*,size_t){return 0;}
int psa_hash_finish(psa_hash_operation_t*,uint8_t* out,size_t,size_t* size){memset(out,0x11,32);*size=32;return 0;}
int psa_hash_abort(psa_hash_operation_t*){return 0;}
'''
        cases = r'''
int main(){
    wali_cloud::Client client;
    client.board_="wali-main-v1";client.project_="xiaozhi";client.marker_="WALI_CLOUD_OTA_V1|wali-main-v1|1|";
    strcpy(client.cfg_.id,"one");strcpy(client.cfg_.token,"secret");
    strcpy(client.record_.task,"11111111111111111111111111111111");strcpy(client.record_.version,"2.5.1");
    std::string elf(64,'2');strcpy(client.record_.elf,elf.c_str());
    strcpy(description.version,"2.5.1");strcpy(description.project_name,"xiaozhi");memset(description.app_elf_sha256,0x22,32);
    firmware=std::string(4096,'x');firmware.replace(95,client.marker_.size(),client.marker_); // marker crosses reads
    cJSON* task=cJSON_CreateObject();
    cJSON_AddNumberToObject(task,"size",4096);cJSON_AddNumberToObject(task,"protocol",1);cJSON_AddNumberToObject(task,"config_schema",1);
    cJSON_AddStringToObject(task,"board","wali-main-v1");cJSON_AddStringToObject(task,"project_name","xiaozhi");cJSON_AddStringToObject(task,"chip","esp32s3");
    cJSON_AddStringToObject(task,"sha256",std::string(64,'1').c_str());cJSON_AddStringToObject(task,"elf_sha",elf.c_str());
    cJSON_AddStringToObject(task,"release_id","release");cJSON_AddStringToObject(task,"download_url","https://api.hdlbot.cn/api/v1/ota/firmwares/release/download");
    assert(client.Download(task)&&selected&&ended);
    auto reset=[&](){selected=false;ended=false;abort_called=false;status=200;write_ok=end_ok=connect_ok=persist_ok=true;cut=false;strcpy(description.project_name,"xiaozhi");};
    reset();cut=true;assert(!client.Download(task)&&!selected&&abort_called);
    reset();status=403;assert(!client.Download(task)&&!selected);
    reset();write_ok=false;assert(!client.Download(task)&&!selected&&abort_called);
    reset();end_ok=false;assert(!client.Download(task)&&!selected);
    reset();connect_ok=false;assert(!client.Download(task)&&!selected);
    reset();strcpy(description.project_name,"wrong");assert(!client.Download(task)&&!selected&&abort_called);
    reset();cJSON_SetValuestring(cJSON_GetObjectItem(task,"sha256"),std::string(64,'f').c_str());assert(!client.Download(task)&&!selected&&abort_called);
    reset();cJSON_SetValuestring(cJSON_GetObjectItem(task,"sha256"),std::string(64,'1').c_str());firmware=std::string(4096,'x');assert(!client.Download(task)&&!selected&&abort_called);
    reset();cJSON_SetValuestring(cJSON_GetObjectItem(task,"board"),"wali-eyes-v1");assert(!client.Download(task)&&!selected);
    reset();cJSON_SetValuestring(cJSON_GetObjectItem(task,"board"),"wali-main-v1");cJSON_SetValuestring(cJSON_GetObjectItem(task,"download_url"),"https://evil.invalid/app.bin");assert(!client.Download(task)&&!selected);
    // Startup cannot be called success while IDF validation is pending.
    reply="{\"phase\":\"rebooting\"}";strcpy(client.record_.phase,"rebooting");ota_state=0;client.Recover();assert(client.record_.task[0]);
    ota_state=ESP_OTA_IMG_VALID;client.Recover();assert(!client.record_.task[0]);
    cJSON_Delete(task);
}
'''
        with tempfile.TemporaryDirectory(dir=root.parent / ".tmp") as directory:
            cpp = Path(directory) / "client.cc"
            exe = Path(directory) / ("client.exe" if os.name == "nt" else "client")
            cpp.write_text(harness + implementation + cases, encoding="utf-8")
            result = subprocess.run([compiler, "-std=c++17", "-I" + str(cjson), str(cpp), str(cjson / "cJSON.c"), "-o", str(exe)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            result = subprocess.run([str(exe)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            if os.name == "nt":
                for _ in range(20):
                    try:
                        exe.unlink()
                        break
                    except PermissionError:
                        time.sleep(.1)


if __name__ == "__main__":
    unittest.main()
