#pragma once
#include <cstdint>

// Latest-value control, serialized by the motor task's mutex. No motion queue.
class WaliMotorState {
public:
    static constexpr uint64_t kLeaseUs = 2000000;
    struct Output {
        int a = 0, b = 0;
    };
    bool connected = false, inhibited = false;
    int target_a = 0, target_b = 0;
    uint64_t deadline = 0;
    uint32_t generation = 1;
    void Stop() {
        target_a = target_b = 0;
        deadline = 0;
        generation = generation >= 0x7fffffff ? 1 : generation + 1;
    }
    void SetConnected(bool value) {
        if (connected && !value)
            Stop();
        connected = value;
    }
    void SetInhibited(bool value) {
        if (!inhibited && value)
            Stop();
        inhibited = value;
    }
    bool SetPwm(int a, int b, uint64_t now) {
        if (!connected || inhibited || a < -100 || a > 100 || b < -100 || b > 100)
            return false;
        if (deadline && now >= deadline) {
            Stop();
            return false;
        }
        target_a = a;
        target_b = b;
        deadline = (a || b) ? now + kLeaseUs : 0;
        return true;
    }
    Output Tick(uint64_t now) {
        if ((target_a || target_b || deadline) &&
            (!connected || inhibited || (deadline && now >= deadline)))
            Stop();
        return {a_.Update(target_a, now), b_.Update(target_b, now)};
    }

private:
    struct Channel {
        int output = 0, last_sign = 0;
        uint64_t zero_since = 0;
        int Update(int target, uint64_t now) {
            const int sign = (target > 0) - (target < 0);
            if (sign == 0 || (last_sign && sign != last_sign && output != 0)) {
                if (output != 0)
                    zero_since = now;
                output = 0;
                return 0;
            }
            if (last_sign && sign != last_sign && now - zero_since < 100000)
                return 0;
            output = target;
            last_sign = sign;
            return output;
        }
    } a_, b_;
};
