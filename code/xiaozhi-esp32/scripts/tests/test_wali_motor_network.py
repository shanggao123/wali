"""Keep Wi-Fi responsive during motor debugging without changing audio policy."""
from pathlib import Path
import unittest
import test_ota_upgrade as host_compile


class MotorNetworkTests(unittest.TestCase):
    def test_debug_boost_and_restore_latest_requested_level(self):
        board = (Path(__file__).resolve().parents[2] /
                 "main/boards/wali-main-v1/wali_main_board.cc").read_text(encoding="utf-8")
        def method(signature):
            start = board.index(signature)
            end = board.index("\n    }", start) + len("\n    }")
            return board[start:end]
        setter = method("void SetPowerSaveLevel(PowerSaveLevel level) override")
        policy = method("void ApplyMotorNetworkPolicy()")
        source = r'''
#include <atomic>
#include <cassert>
#include <vector>
#define WALI_ENABLE_MOTOR_WEB 1
enum class PowerSaveLevel { LOW_POWER, BALANCED, PERFORMANCE };
struct WifiBoard {
    std::vector<PowerSaveLevel> calls;
    virtual void SetPowerSaveLevel(PowerSaveLevel level) { calls.push_back(level); }
};
struct MotorWeb { bool active=false; bool LowLatencyActive()const{return active;} };
struct Board : WifiBoard {
    MotorWeb motor_web_;
    std::atomic<PowerSaveLevel> requested_power_level_{PowerSaveLevel::LOW_POWER};
    std::atomic<PowerSaveLevel> effective_power_level_{PowerSaveLevel::LOW_POWER};
'''+setter+policy+r'''
};
int main(){
    using P=PowerSaveLevel;
    Board board;
    board.SetPowerSaveLevel(P::LOW_POWER);assert(board.calls.back()==P::LOW_POWER);
    board.motor_web_.active=true;board.ApplyMotorNetworkPolicy();
    assert(board.calls.back()==P::PERFORMANCE);
    const auto count=board.calls.size();board.ApplyMotorNetworkPolicy();assert(board.calls.size()==count);
    // Ending a conversation must not re-enable modem sleep during live PWM.
    board.SetPowerSaveLevel(P::LOW_POWER);assert(board.calls.back()==P::PERFORMANCE);
    board.SetPowerSaveLevel(P::BALANCED);assert(board.calls.back()==P::PERFORMANCE);
    board.motor_web_.active=false;board.ApplyMotorNetworkPolicy();assert(board.calls.back()==P::BALANCED);
    board.SetPowerSaveLevel(P::PERFORMANCE);board.motor_web_.active=true;
    board.ApplyMotorNetworkPolicy();board.motor_web_.active=false;board.ApplyMotorNetworkPolicy();
    assert(board.calls.back()==P::PERFORMANCE);
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, source)
