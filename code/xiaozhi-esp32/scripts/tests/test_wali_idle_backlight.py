"""Check idle timing, wake-up and preservation of the user's brightness."""
from pathlib import Path
import unittest
import test_ota_upgrade as host_compile


class WaliIdleBacklightTests(unittest.TestCase):
    def test_idle_policy_and_physical_output(self):
        source = (Path(__file__).resolve().parents[2] /
                  "main/boards/wali-main-v1/wali_idle_backlight.h").read_text(encoding="utf-8")
        production = "class WaliIdleBacklight" + source.split("class WaliIdleBacklight", 1)[1].split("#endif", 1)[0]
        harness = r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <mutex>
#define ESP_LOGI(...)
#define ESP_ERROR_CHECK(value) assert((value)==0)
using gpio_num_t=int;
enum { ESP_TIMER_TASK };
struct esp_timer_create_args_t {
    void (*callback)(void*); void* arg; int dispatch_method; const char* name; bool skip_unhandled_events;
};
struct Timer { esp_timer_create_args_t args; bool active=false; };
using esp_timer_handle_t=Timer*;
esp_timer_handle_t timer=nullptr;
int esp_timer_create(const esp_timer_create_args_t* args, esp_timer_handle_t* output) {
    timer=new Timer{*args}; *output=timer; return 0;
}
bool esp_timer_is_active(esp_timer_handle_t t) { return t->active; }
int esp_timer_start_periodic(esp_timer_handle_t t, int) { assert(!t->active); t->active=true; return 0; }
int esp_timer_stop(esp_timer_handle_t t) { t->active=false; return 0; }
int esp_timer_delete(esp_timer_handle_t t) { delete t; timer=nullptr; return 0; }
void ticks(int count=100) { for(int i=0; i<count && timer->active; ++i) timer->args.callback(timer->args.arg); }
int physical_brightness=0;
struct PwmBacklight {
    int nominal=0, set_calls=0;
    PwmBacklight(gpio_num_t, bool) {}
    void SetBrightness(uint8_t value) { nominal=value; ++set_calls; SetBrightnessImpl(value); }
    int brightness() const { return nominal; }
protected:
    virtual void SetBrightnessImpl(uint8_t value) { physical_brightness=value; }
};
'''
        checks = r'''
int main() {
    WaliScreenIdleTimer idle(60000000);
    idle.Touch(1000000);
    assert(!idle.ShouldDim(60000000,true));
    assert(idle.ShouldDim(61000000,true));
    // Voice, info page, notification, OTA or fault all disallow idle dimming.
    assert(!idle.ShouldDim(62000000,false));
    assert(!idle.ShouldDim(121999999,true));
    assert(idle.ShouldDim(122000000,true));
    idle.Touch(123000000);
    assert(!idle.ShouldDim(124000000,true));
    assert(!idle.ShouldDim(100,true));
    WaliIdleBacklight light(21,false,20);
    light.SetBrightness(40);
    light.SetIdleDimmed(true); ticks();
    assert(physical_brightness==20 && light.brightness()==40 && light.set_calls==1);
    light.SetBrightness(75); // A new nominal value during dimming remains capped.
    assert(physical_brightness==20 && light.brightness()==75);
    light.SetIdleDimmed(false); ticks();
    assert(physical_brightness==75 && light.brightness()==75 && light.set_calls==2);
    light.SetBrightness(12);
    light.SetIdleDimmed(true); ticks();
    assert(physical_brightness==12); // Dimming must never make a dim screen brighter.
    light.SetIdleDimmed(false); ticks();
    assert(physical_brightness==12);
    light.SetBrightness(90);
    light.SetIdleDimmed(true); ticks(20);
    light.SetIdleDimmed(false); ticks();
    assert(physical_brightness==90 && light.set_calls==4);
    light.SetIdleDimmed(false);
    assert(!timer->active);
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, harness + production + checks)


if __name__ == "__main__":
    unittest.main()
