"""Exercise live motor values, stop/lease expiry and reversal dead time."""
from pathlib import Path
import unittest
import test_ota_upgrade as host_compile


class MotorStateTests(unittest.TestCase):
    def test_live_pwm_and_stopping(self):
        header = (Path(__file__).resolve().parents[2] /
                  "main/boards/wali-main-v1/wali_motor_state.h").as_posix()
        source = f'#include "{header}"\n#include <cassert>\n' + r'''
int main() {
    WaliMotorState motor;
    auto output=motor.Tick(0);
    assert(output.a==0 && output.b==0);
    assert(!motor.SetPwm(20,20,0));
    motor.SetConnected(true);
    assert(motor.SetPwm(20,40,1000));
    output=motor.Tick(1000); assert(output.a==20 && output.b==40);
    // Latest values replace the previous values while already running.
    assert(motor.SetPwm(100,0,2000));
    output=motor.Tick(2000); assert(output.a==100 && output.b==0);
    assert(!motor.SetPwm(101,0,3000) && !motor.SetPwm(0,-101,3000));
    assert(motor.target_a==100);
    assert(motor.SetPwm(-50,0,4000));
    output=motor.Tick(4000); assert(output.a==0);
    output=motor.Tick(103999); assert(output.a==0);
    output=motor.Tick(104000); assert(output.a==-50);
    // Heartbeat renews the lease without stopping or changing the output.
    assert(motor.SetPwm(-50,0,700000));
    output=motor.Tick(700000+WaliMotorState::kLeaseUs-1); assert(output.a==-50);
    output=motor.Tick(700000+WaliMotorState::kLeaseUs); assert(output.a==0 && motor.target_a==0);
    motor=WaliMotorState{};motor.SetConnected(true); // Independent stop/disconnect scenarios.
    assert(motor.SetPwm(25,-25,2000001));
    motor.Tick(2100001);
    motor.Stop(); output=motor.Tick(2100002); assert(output.a==0 && output.b==0);
    assert(motor.SetPwm(10,10,2300000)); motor.Tick(2300000);
    motor.SetConnected(false); output=motor.Tick(2300001); assert(output.a==0 && output.b==0);
    motor.SetConnected(true); output=motor.Tick(2400000); assert(output.a==0 && output.b==0);
    motor.SetInhibited(true); assert(!motor.SetPwm(10,10,2500000));
    output=motor.Tick(2500000); assert(output.a==0 && output.b==0);
    motor.SetInhibited(false); output=motor.Tick(2600000); assert(output.a==0 && output.b==0);
    assert(motor.SetPwm(0,0,2700000) && motor.deadline==0);
    // Explicit zero must also preserve the reversal interval.
    assert(motor.SetPwm(20,0,3000000)); motor.Tick(3000000);
    assert(motor.SetPwm(0,0,3000010)); motor.Tick(3000010);
    assert(motor.SetPwm(-20,0,3000020)); output=motor.Tick(3000020); assert(output.a==0);
    output=motor.Tick(3100010); assert(output.a==-20);
    // A late packet cannot renew an expired stream before the worker's next tick.
    const auto old_generation=motor.generation;
    assert(!motor.SetPwm(-20,0,3000020+WaliMotorState::kLeaseUs));
    assert(motor.target_a==0 && motor.generation!=old_generation);
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, source)

    def test_stop_invalidates_delayed_values(self):
        root = Path(__file__).resolve().parents[2]
        controller = (root / "main/boards/wali-main-v1/wali_motor_controller.h").read_text(encoding="utf-8")
        method = "bool StopForClient(" + controller.split("bool StopForClient(", 1)[1].split("Snapshot GetSnapshot", 1)[0]
        header = (root / "main/boards/wali-main-v1/wali_motor_state.h").as_posix()
        source = f'#include "{header}"\n#include <cassert>\n#include <mutex>\n#include <string>\n' + r'''
uint64_t clock_us=1000;
uint64_t esp_timer_get_time(){return clock_us;}
struct Controller {
 std::mutex mutex_;
 WaliMotorState state_;
 bool ready_=true,fault_=false,cloud_blocked_=false;
 uint32_t owner_=0;
 const char* rejection_="";
'''+method+r'''
};
int main(){
 Controller c;c.state_.SetConnected(true);auto generation=c.state_.generation;
 assert(c.SetPwm(20,20,generation,1));c.state_.Tick(clock_us);
 assert(!c.SetPwm(30,30,generation,2));assert(std::string(c.rejection_)=="other_controller");
 c.StopForClient(2,false);assert(c.owner_==1 && c.state_.target_a==20);
 c.StopForClient(2,true);assert(c.owner_==0 && c.state_.target_a==0);
 assert(!c.SetPwm(30,30,generation,1));assert(std::string(c.rejection_)=="control_expired");
 generation=c.state_.generation;assert(c.SetPwm(40,40,generation,2));
 c.StopForClient(1,false);assert(c.owner_==2 && c.state_.target_a==40);
 c.StopForClient(2,false);assert(c.owner_==0 && c.state_.target_a==0);
 generation=c.state_.generation;assert(c.SetPwm(40,40,generation,1));
 clock_us+=WaliMotorState::kLeaseUs;c.state_.Tick(clock_us);assert(!c.SetPwm(40,40,generation,1));
 generation=c.state_.generation;c.state_.SetConnected(false);c.state_.SetConnected(true);
 assert(!c.SetPwm(50,50,generation,1));
 generation=c.state_.generation;assert(c.SetPwm(20,20,generation,1));
 c.state_.SetInhibited(true);c.state_.SetInhibited(false);
 assert(!c.SetPwm(20,20,generation,1));
 c.owner_=0;
 assert(c.SetPwm(0,0,c.state_.generation,1));assert(c.owner_==0);
 c.cloud_blocked_=true;
 assert(!c.SetPwm(20,20,c.state_.generation,1));
 assert(std::string(c.rejection_)=="cloud_action_active");
 c.cloud_blocked_=false;
 assert(c.SetPwm(20,20,c.state_.generation,1));
}
'''
        host_compile.OtaUpgradeTests.compile_and_run(self, source)
