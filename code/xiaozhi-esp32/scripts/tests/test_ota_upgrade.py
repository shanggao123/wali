"""Exercise the production downloader with deterministic HTTP/flash stubs."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class OtaUpgradeTests(unittest.TestCase):
    def compile_and_run(self, source):
        compiler = shutil.which("g++")
        fallback = Path("D:/software/mingw64/bin/g++.exe")
        if not compiler and fallback.exists():
            compiler = str(fallback)
        if not compiler:
            self.skipTest("C++ host compiler unavailable")
        # Windows antivirus may briefly retain an already-exited test executable.
        # Ignore only temporary-file cleanup errors; compile/run assertions still fail normally.
        with tempfile.TemporaryDirectory(prefix="wali-ota-test-", ignore_cleanup_errors=os.name == "nt") as directory:
            cpp = Path(directory) / "ota_test.cc"
            executable = Path(directory) / ("ota_test.exe" if os.name == "nt" else "ota_test")
            cpp.write_text(source, encoding="utf-8")
            compiled = subprocess.run([compiler, "-std=c++17", str(cpp), "-o", str(executable)],
                                      capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stderr)
            executed = subprocess.run([str(executable)], capture_output=True, text=True)
            self.assertEqual(executed.returncode, 0, executed.stderr)

    def test_download_phases_failures_and_optional_observer(self):
        source = (Path(__file__).resolve().parents[2] / "main/ota.cc").read_text(encoding="utf-8")
        implementation = source.split("namespace {\nstd::mutex upgrade_observer_mutex;", 1)[1]
        implementation = "namespace {\nstd::mutex upgrade_observer_mutex;" + implementation.split(
            "bool Ota::StartUpgrade", 1
        )[0]
        harness = r'''
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#define ESP_LOGI(...)
#define ESP_LOGE(...)
#define MALLOC_CAP_INTERNAL 0
#define OTA_WITH_SEQUENTIAL_WRITES 0
#define ESP_OK 0
#define ESP_ERR_OTA_VALIDATE_FAILED 1
using esp_err_t = int;
using esp_ota_handle_t = int;
struct esp_partition_t { const char* label = "ota_1"; unsigned address = 0; size_t size = 20000; } partition;
struct esp_image_header_t { char data[24]; };
struct esp_image_segment_header_t { char data[8]; };
struct esp_app_desc_t { char data[256]; };
int fail_at = 0, bytes_read = 0, aborted = 0, selected = 0, written = 0;
size_t body_length = 8192, available = 8192;
bool allocation_failed = false;
const esp_partition_t* esp_ota_get_next_update_partition(void*) { return fail_at == 1 ? nullptr : &partition; }
int esp_ota_begin(const esp_partition_t*, int, int* handle) { *handle=1; return fail_at == 6; }
int esp_ota_abort(int) { ++aborted; return 0; }
int esp_ota_write(int handle, const void*, size_t size) { assert(handle == 1); written += size; return fail_at == 7; }
int esp_ota_end(int) { return fail_at == 8; }
int esp_ota_set_boot_partition(const esp_partition_t*) { if(fail_at == 9) return 1; ++selected; return 0; }
const char* esp_err_to_name(int) { return "stub"; }
void* heap_caps_malloc(size_t size, int) { return allocation_failed ? nullptr : malloc(size); }
void heap_caps_free(void* value) { free(value); }
long long esp_timer_get_time() { static long long tick=0; return tick += 600000; }
struct Error { std::string ToString() const { return "stub"; } };
template<class T> struct Result {
    T value{}; bool valid=true;
    Result(T v) : value(v) {}
    Result(Error) : valid(false) {}
    explicit operator bool() const { return valid; }
    T operator*() const { return value; }
    Error error() const { return {}; }
};
struct Http {
    Result<bool> Open(const char*, const std::string&) {
        if(fail_at == 2) return Error{}; return true;
    }
    Result<int> GetStatusCode() { return fail_at == 3 ? 503 : 200; }
    size_t GetBodyLength() { return body_length; }
    Result<int> Read(char* buffer, size_t capacity) {
        if(fail_at == 5 && bytes_read >= 4096) return Error{};
        size_t count = std::min(capacity, available - bytes_read);
        memset(buffer, 0xe9, count); bytes_read += count; return static_cast<int>(count);
    }
    void Close() {}
};
struct Network { std::unique_ptr<Http> CreateHttp(int) { return std::make_unique<Http>(); } };
struct Board {
    static Board& GetInstance() { static Board board; return board; }
    Network* GetNetwork() { static Network network; return &network; }
};
struct Ota {
    enum class UpgradePhase { Downloading, Validating, Rebooting, Failed };
    using UpgradeObserver = std::function<void(UpgradePhase, int, const char*)>;
    static void SetUpgradeObserver(UpgradeObserver);
    static bool Upgrade(const std::string&, std::function<void(int, size_t)>);
};
'''
        checks = r'''
int main() {
    using P = Ota::UpgradePhase;
    std::vector<P> phases;
    std::string reason;
    Ota::SetUpgradeObserver([&](P phase, int percent, const char* detail) {
        assert(percent >= 0 && percent <= 100); phases.push_back(phase); reason=detail;
    });
    auto reset = [&]() {
        phases.clear(); reason.clear(); bytes_read=aborted=selected=written=fail_at=0;
        body_length=available=8192; allocation_failed=false;
    };
    reset(); assert(Ota::Upgrade("http://test", {}));
    assert(phases.front()==P::Downloading && phases[phases.size()-2]==P::Validating);
    assert(phases.back()==P::Rebooting && written==8192 && selected==1 && aborted==0);
    const char* errors[] = {"", "partition", "http_connect", "http_status", "image_size",
                            "interrupted", "flash_begin", "flash_write", "image_validation", "boot_select"};
    for(int failure=1; failure<=9; ++failure) {
        reset(); fail_at=failure; if(failure==4) body_length=0;
        assert(!Ota::Upgrade("http://test", {}));
        assert(phases.back()==P::Failed && reason==errors[failure] && selected==0);
        if(failure==5 || failure==7) assert(aborted==1);
    }
    reset(); available=4096; assert(!Ota::Upgrade("http://test", {}));
    assert(reason=="interrupted" && aborted==1 && selected==0);
    reset(); body_length=available=100; assert(!Ota::Upgrade("http://test", {}));
    assert(reason=="image_validation" && written==0 && selected==0);
    reset(); body_length=30000; assert(!Ota::Upgrade("http://test", {}));
    assert(reason=="image_size" && written==0);
    reset(); allocation_failed=true; assert(!Ota::Upgrade("http://test", {}));
    assert(reason=="memory");
    reset(); Ota::SetUpgradeObserver({}); assert(Ota::Upgrade("http://test", {}));
    assert(phases.empty() && selected==1);
}
'''
        self.compile_and_run(harness + implementation + checks)

    def test_boot_validation_interrupt_and_rollback(self):
        source = (Path(__file__).resolve().parents[2] /
                  "main/boards/wali-main-v1/wali_ota_status.h").read_text(encoding="utf-8")
        implementation = "class WaliOtaStatus" + source.split("class WaliOtaStatus", 1)[1].split("#endif", 1)[0]
        harness = r'''
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#define ESP_LOGI(...)
#define ESP_OK 0
struct Ota { enum class UpgradePhase { Downloading, Validating, Rebooting, Failed }; };
struct WaliStatusDisplay {
    std::string phase, reason; int percent=0, presentations=0;
    void DismissUpgradeResult() {}
    void ShowUpgrade(const std::string& p, int value, const std::string& r) {
        phase=p; percent=value; reason=r; ++presentations;
    }
};
std::map<std::string, std::string> storage;
int nvs_writes=0;
struct Settings {
    Settings(const std::string&, bool=false) {}
    std::string GetString(const std::string& key) { return storage[key]; }
    void SetString(const std::string& key, const std::string& value) { storage[key]=value; ++nvs_writes; }
    void EraseKey(const std::string& key) { storage.erase(key); ++nvs_writes; }
};
struct esp_partition_t { const char* label; unsigned char hash; } old_slot{"ota_0",1}, new_slot{"ota_1",2};
const esp_partition_t* running=&old_slot;
const esp_partition_t* boot=&new_slot;
struct esp_app_desc_t { unsigned char app_elf_sha256[32]; };
enum esp_ota_img_states_t { ESP_OTA_IMG_UNDEFINED, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };
esp_ota_img_states_t state=ESP_OTA_IMG_PENDING_VERIFY;
const esp_partition_t* esp_ota_get_running_partition() { return running; }
const esp_partition_t* esp_ota_get_boot_partition() { return boot; }
int esp_ota_get_partition_description(const esp_partition_t* part, esp_app_desc_t* app) {
    memset(app->app_elf_sha256, part->hash, 32); return 0;
}
int esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* result) { *result=state; return 0; }
struct cJSON {};
void cJSON_AddStringToObject(cJSON*, const char*, const char*) {}
void cJSON_AddNumberToObject(cJSON*, const char*, int) {}
'''
        checks = r'''
int main() {
    using P=Ota::UpgradePhase;
    WaliStatusDisplay display;
    WaliOtaStatus tracker; tracker.Attach(&display); tracker.PollBootResult();
    assert(display.presentations==0);
    tracker.Update(P::Downloading,0);
    assert(storage["pending"]=="writing" && nvs_writes==1);
    tracker.Update(P::Downloading,50); tracker.Update(P::Validating,100);
    assert(nvs_writes==1);
    tracker.Update(P::Rebooting,100);
    assert(nvs_writes==2);
    running=&new_slot;
    WaliOtaStatus restarted; restarted.Attach(&display); restarted.PollBootResult();
    assert(display.phase=="boot_check" && !storage["pending"].empty());
    state=ESP_OTA_IMG_VALID; restarted.PollBootResult();
    assert(display.phase=="success" && storage.count("pending")==0);
    storage["pending"]="writing";
    WaliOtaStatus interrupted; interrupted.Attach(&display); interrupted.PollBootResult();
    assert(display.phase=="failed" && display.reason=="interrupted");
    tracker.Update(P::Downloading,0); tracker.Update(P::Rebooting,100);
    running=&old_slot;
    WaliOtaStatus rolled_back; rolled_back.Attach(&display); rolled_back.PollBootResult();
    assert(display.phase=="failed" && display.reason=="rollback");
    tracker.Update(P::Downloading,0); tracker.Update(P::Failed,0,"image_validation");
    assert(storage.count("pending")==0 && display.reason=="image_validation");
}
'''
        self.compile_and_run(harness + implementation + checks)


if __name__ == "__main__":
    unittest.main()
