"""Run production startup selection/sweep against a deterministic servo stub."""
from pathlib import Path
import unittest
import test_ota_upgrade as host_compile


class WaliServoStartupTests(unittest.TestCase):
    def test_arms_saved_limits_skip_uncalibrated_and_interrupt(self):
        root = Path(__file__).resolve().parents[2]
        source = (root / "main/boards/wali-main-v1/wali_servo_controller.h").read_text(encoding="utf-8")
        selection = "bool RequestStartupPosition()" + source.split("bool RequestStartupPosition()", 1)[1].split("void SetInhibited", 1)[0]
        sweep = "bool StartupSelfTest()" + source.split("bool StartupSelfTest()", 1)[1].split("void StopOutputs", 1)[0]
        config = (root / "main/boards/wali-main-v1/wali_servo_config.h").as_posix()
        harness = r'''
#include <array>
#include <atomic>
#include <cassert>
#include <mutex>
#include <tuple>
#include <vector>
#define ESP_LOGW(...)
#define ESP_LOGI(...)
#define WALI_SERVO_BOOT_SELF_TEST_STEP_MS 50
'''+f'#include "{config}"\n'+r'''
class Controller {
public:
    enum class Kind { GroupReference };
    struct Command { Kind kind; bool startup=false; std::array<int,9> targets; };
    struct Channel { WaliServoChannelConfig config; bool referenced=true; };
    struct Snapshot { std::array<Channel,9> channels; };
    std::array<WaliServoChannelConfig,9> channels_=kWaliServoChannels;
    std::mutex mutex_;
    std::atomic<bool> stop_requested_{false}, inhibited_{false};
    std::atomic<int> self_test_channel_{-1};
    Command queued{};
    std::vector<std::tuple<int,int,int>> moves;
    int interrupt_at=-1;
    bool Submit(const Command& command) { queued=command; return true; }
    Snapshot GetSnapshot() {
        Snapshot state{};
        for(size_t i=0;i<9;++i) state.channels[i].config=channels_[i];
        return state;
    }
    bool Ramp(int index,int angle,int step) {
        moves.emplace_back(index,angle,step);
        if(int(moves.size())==interrupt_at) { stop_requested_.store(true); return false; }
        return true;
    }
'''
        checks = r'''
};
int main() {
    Controller controller;
    assert(controller.RequestStartupPosition());
    assert(controller.queued.startup);
    assert(controller.queued.targets[7]==105 && controller.queued.targets[8]==115);
    assert(controller.StartupSelfTest() && controller.moves.size()==27);
    assert(controller.moves[21]==std::make_tuple(7,30,50));
    assert(controller.moves[22]==std::make_tuple(7,180,50));
    assert(controller.moves[23]==std::make_tuple(7,105,50));
    assert(controller.moves[24]==std::make_tuple(8,70,50));
    assert(controller.moves[26]==std::make_tuple(8,115,50));
    // Use the loaded configuration, even when it differs from code defaults.
    controller.channels_[7].minimum=40; controller.channels_[7].neutral=110;
    controller.channels_[8].calibrated=false;
    controller.moves.clear();
    assert(controller.RequestStartupPosition());
    assert(controller.queued.targets[7]==110 && controller.queued.targets[8]==-1);
    assert(controller.StartupSelfTest() && controller.moves.size()==24);
    assert(controller.moves[21]==std::make_tuple(7,40,50));
    assert(controller.moves[23]==std::make_tuple(7,110,50));
    controller.moves.clear(); controller.interrupt_at=22;
    assert(!controller.StartupSelfTest() && controller.moves.size()==22);
    controller.moves.clear(); controller.stop_requested_.store(false);
    controller.inhibited_.store(true);
    assert(!controller.StartupSelfTest() && controller.moves.empty());
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, harness + selection + sweep + checks)
