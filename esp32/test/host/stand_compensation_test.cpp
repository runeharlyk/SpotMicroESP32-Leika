// Host test of the stand state's IMU compensation, built and run by test_host_programs.py.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <utility>
#include <motion_states/stand_state.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

class Stand : public StandState {
  public:
    using StandState::begin;
    using StandState::handleCommand;
    using StandState::step;
    float rollIntegral() const { return omega_levelling.integral; }
    float pitchIntegral() const { return psi_levelling.integral; }
    bool held() const { return omega_levelling.held || psi_levelling.held; }
};

static constexpr float DEG = 0.017453292f;
static constexpr float DT = 0.02f;
// The takeover's hold: MotionState::FEET_EASE_S.
static constexpr float FEET_EASE = 0.5f;

// A stand on a floor tilted by (roll, pitch) degrees, its IMU reading the floor's tilt less the body's attitude, as
// measured on the Pico (a positive omega lowers the roll and a positive psi lowers the pitch) and in the simulation.
// Lifted, as on a stand or in a hand, the legs no longer tilt the body: the IMU reads (roll, pitch) whatever they do.
// A real body follows its legs late and short of the way (servo lag, compliance, the IMU's filter): `lag_s` and `share`
// stand in for that, and the tilt is what the floor's body has reached of the attitude. `noise` (degrees, one sigma)
// varies each sample independently.
struct Slope {
    Stand stand;
    body_state_t body;
    float roll = 0, pitch = 0;
    bool lifted = false;
    float lag_s = 0, share = 1;
    float tilt_omega = 0, tilt_psi = 0;
    float noise = 0;
    std::mt19937 random {1};
    std::normal_distribution<float> gauss;

    Slope(float roll, float pitch) : roll(roll), pitch(pitch) {
        stand.configure(KIN_CONFIG_SPOTMICRO_ESP32_MINI);
        stand.begin();
    }

    ImuSample imu() const {
        ImuSample sample;
        sample.rpy = lifted ? Vec3 {roll * DEG, pitch * DEG, 0}
                            : Vec3 {(roll - tilt_omega) * DEG, (pitch - tilt_psi) * DEG, 0};
        return sample;
    }

    void run(float seconds, float dt = DT) {
        for (int i = 0; i < static_cast<int>(seconds / dt + 0.5f); i++) {
            ImuSample sample = imu();
            if (noise > 0) {
                sample.rpy[0] += noise * DEG * gauss(random);
                sample.rpy[1] += noise * DEG * gauss(random);
            }
            stand.updateImuOffsets(sample);
            stand.step(body, dt);
            const float follow = lag_s > 0 ? 1 - std::exp(-dt / lag_s) : 1;
            tilt_omega += (share * body.omega - tilt_omega) * follow;
            tilt_psi += (share * body.psi - tilt_psi) * follow;
        }
    }
};

// The body angles the stand state settles at for a robot tilted by (roll, pitch), REP-103 radians.
static body_state_t settleAt(float roll, float pitch) {
    ImuSample imu;
    imu.rpy = {roll, pitch, 0};
    Stand stand;
    stand.configure(KIN_CONFIG_SPOTMICRO_ESP32_MINI);
    stand.begin();
    body_state_t body;
    for (int i = 0; i < 1000; i++) {
        stand.updateImuOffsets(imu);
        stand.step(body);
    }
    return body;
}

// Measured on the Pico in STAND (2026-10-01): a positive omega lowered the IMU's REP-103 roll (left side down) and a
// positive psi lowered its pitch (nose up). So both offsets are the measured angle with its sign reversed; with roll
// fed in unreversed the stand drove itself to its 20 degree roll limit.
static void aRobotTiltedLeftSideUpRollsItsBodyBack() {
    const body_state_t body = settleAt(5 * DEG, 0);
    CHECK(body.omega > 1);
    CHECK(body.psi > -0.1f && body.psi < 0.1f);
}

static void aRobotTiltedNoseDownLiftsItsNose() {
    const body_state_t body = settleAt(0, 5 * DEG);
    CHECK(body.psi > 1);
    CHECK(body.omega > -0.1f && body.omega < 0.1f);
}

// The proportional term alone, at gain 1, settled with half the slope left; the integral takes the rest, down to the
// 1.5 degree deadband.
static void aSlopeIsLevelledToTheDeadbandWithoutOvershoot() {
    Slope slope(6, -8);
    float overshoot = 0;
    for (int i = 0; i < 500; i++) {
        slope.run(DT);
        overshoot = std::max({overshoot, -slope.imu().rpy[0] / DEG, slope.imu().rpy[1] / DEG});
    }
    CHECK(std::fabs(slope.imu().rpy[0]) < 1.55f * DEG);
    CHECK(std::fabs(slope.imu().rpy[1]) < 1.55f * DEG);
    CHECK(overshoot < 0.1f);
}

// The stick's tilt is an attitude to hold: with the proportional term alone a flat floor gave half of it, with the
// integral all of it but the deadband.
static void aCommandedTiltIsHeldToTheDeadband() {
    Slope flat(0, 0);
    CommandMsg cmd {};
    cmd.ry = 0.5f;
    cmd.h = 0.5f;
    flat.stand.handleCommand(cmd);
    const float commanded = 0.5f * KIN_CONFIG_SPOTMICRO_ESP32_MINI.max_pitch;
    float highest = 0;
    for (int i = 0; i < 500; i++) {
        flat.run(DT);
        highest = std::max(highest, flat.body.psi);
    }
    CHECK(std::fabs(flat.body.psi - commanded) < 1.55f);
    CHECK(highest < commanded + 0.1f);
}

// On a slope steeper than the roll limit the output sits at the limit: the integral stops where the proportional
// term plus it reaches the limit instead of running on to the limit itself, so it lets go fast once the slope ends.
static void aSlopeBeyondTheLimitDoesNotWindTheIntegralUp() {
    Slope steep(30, 0);
    steep.run(10);
    const float limit = KIN_CONFIG_SPOTMICRO_ESP32_MINI.max_roll;
    CHECK(std::fabs(steep.body.omega - limit) < 0.01f);
    CHECK(std::fabs(steep.stand.rollIntegral() - (limit - (30 - limit))) < 0.25f);
}

static void aStateTakingOverStartsWithoutTheIntegral() {
    Slope slope(0, 8);
    slope.run(10);
    CHECK(slope.stand.pitchIntegral() > 3);
    slope.stand.resetSmoothing();
    CHECK(slope.stand.pitchIntegral() == 0);
}

// The first tick after the motion loop was idle can carry a long dt; it integrates no more than MAX_INTEGRATION_DT.
static void aLongGapBetweenTicksDoesNotKickTheIntegral() {
    Slope slope(0, 0);
    slope.run(1);
    slope.pitch = 8;
    slope.run(2, 2);
    CHECK(slope.stand.pitchIntegral() > 0);
    CHECK(slope.stand.pitchIntegral() <= 8 * 0.05f + 1e-4f);
}

// Until the takeover has settled (the feet's 0.5 s ease) a tilt moves neither the attitude nor the integral.
static void theCompensationHoldsUntilTheTakeoverHasSettled() {
    Slope slope(6, 8);
    slope.run(0.48f);
    CHECK(slope.body.omega == 0 && slope.body.psi == 0);
    CHECK(slope.stand.rollIntegral() == 0 && slope.stand.pitchIntegral() == 0);
    slope.run(0.5f);
    CHECK(slope.body.omega > 1 && slope.body.psi > 1);
}

// The rise from REST tipped the Pico for a moment (2026-10-01: roll -13 and pitch +8 degrees). A tilt that is over by
// the time the rise is leaves the body level at once, instead of tilted by what the compensation had integrated.
static void aTiltDuringTheRiseLeavesNothingBehind() {
    Slope slope(-13, 8);
    slope.run(0.4f);
    slope.roll = slope.pitch = 0;
    slope.run(0.2f);
    CHECK(std::fabs(slope.body.omega) < 0.01f && std::fabs(slope.body.psi) < 0.01f);
    CHECK(slope.stand.rollIntegral() == 0 && slope.stand.pitchIntegral() == 0);
}

// Measured on the Pico on a stand (2026-10-30), feet in the air: the IMU read a steady roll of -1 and pitch of +0.3
// degrees, the gyro integrated under 0.25 degrees in 20 s, and the integral, running on toward its limit, moved the
// joints by 11 to 32 degrees. Held still, at that attitude or further over, the legs settle and stay.
static void aLiftedRobotsLegsStopDrifting() {
    for (const auto& [roll, pitch] : {std::pair {-1.0f, 0.3f}, std::pair {5.0f, -4.0f}}) {
        Slope held(roll, pitch);
        held.lifted = true;
        float most = 0;
        for (int i = 0; i < 500; i++) {
            held.run(DT);
            most = std::max({most, std::fabs(held.stand.rollIntegral()), std::fabs(held.stand.pitchIntegral())});
        }
        const body_state_t settled = held.body;
        for (int i = 0; i < 500; i++) {
            held.run(DT);
            most = std::max({most, std::fabs(held.stand.rollIntegral()), std::fabs(held.stand.pitchIntegral())});
        }
        CHECK(most < 2.2f);
        CHECK(std::fabs(held.body.omega - settled.omega) < 0.01f);
        CHECK(std::fabs(held.body.psi - settled.psi) < 0.01f);
    }
}

// The Pico's IMU roll varies by 0.22 degrees (one sigma) between samples standing (docs/kinematics.md). Held still in
// the air at the firmware's 100 Hz, that variation alone must not pass for the body following the integral.
static void aLiftedRobotsIMUNoiseDoesNotPassForTheBodyFollowing() {
    for (const auto& [roll, pitch] : {std::pair {-1.0f, 0.3f}, std::pair {5.0f, -4.0f}}) {
        Slope held(roll, pitch);
        held.lifted = true;
        held.noise = 0.22f;
        float most = 0;
        for (int i = 0; i < 6000; i++) {
            held.run(0.01f, 0.01f);
            most = std::max({most, std::fabs(held.stand.rollIntegral()), std::fabs(held.stand.pitchIntegral())});
        }
        CHECK(most < 4.5f);
    }
}

// Lifted off a slope and held nose down, the integral that levelled the slope no longer moves the body: it is let go.
static void aRobotLiftedOffASlopeBleedsItsIntegral() {
    Slope slope(0, 8);
    slope.run(10);
    const float stored = slope.stand.pitchIntegral();
    CHECK(stored > 3);
    slope.lifted = true;
    slope.pitch = 4;
    float most = 0;
    for (int i = 0; i < 250; i++) {
        slope.run(DT);
        most = std::max(most, std::fabs(slope.stand.pitchIntegral()));
    }
    CHECK(most < stored + 2.2f);
    CHECK(std::fabs(slope.stand.pitchIntegral()) < 0.01f);
}

// When the IMU's pitch last left the band of 1.6 degrees around level, in seconds after `from`.
static float settledAfter(Slope& slope, float from, float seconds) {
    float settled = 0;
    for (int i = 1; i <= static_cast<int>(seconds / DT + 0.5f); i++) {
        slope.run(DT);
        if (std::fabs(slope.imu().rpy[1]) > 1.6f * DEG) settled = i * DT;
    }
    return settled - from;
}

// Put down on a slope after being held tilted either way, the stand levels as soon as one that started there.
static void aRobotPutDownAfterBeingHeldLevelsLikeAFreshOne() {
    Slope fresh(0, 8);
    const float fresh_settled = settledAfter(fresh, FEET_EASE, 8);
    for (const float held_at : {5.0f, -5.0f}) {
        Slope slope(0, held_at);
        slope.lifted = true;
        slope.run(20);
        slope.lifted = false;
        slope.pitch = 8;
        const float settled = settledAfter(slope, 0, 8);
        CHECK(settled <= fresh_settled + 0.1f);
        CHECK(std::fabs(slope.imu().rpy[1] - fresh.imu().rpy[1]) < 0.05f * DEG);
    }
}

// An attitude error inside the 1.5 degree deadband feeds the proportional term only; one just outside it integrates.
static void anErrorInsideTheDeadbandDoesNotIntegrate() {
    Slope inside(-1.4f, 1.4f);
    inside.lifted = true;
    bool integrated = false;
    for (int i = 0; i < 500; i++) {
        inside.run(DT);
        integrated |= inside.stand.rollIntegral() != 0 || inside.stand.pitchIntegral() != 0;
    }
    CHECK(!integrated);
    CHECK(std::fabs(inside.body.omega + 1.4f) < 0.01f && std::fabs(inside.body.psi - 1.4f) < 0.01f);
    Slope outside(0, 1.6f);
    outside.lifted = true;
    outside.run(1);
    CHECK(outside.stand.pitchIntegral() > 0.7f);
}

// On the floor the body follows the integral, so the response check never holds it: at either tick rate, with the body
// following its legs at once or late and short, on every slope the legs can level and under a tilt commanded on a
// slope, the attitude settles within the deadband without the integral ever being held. A body that follows late
// overshoots after a step, which leaves a window that alone shows a tenth of the integral's travel.
static void onTheFloorTheIntegralIsNeverHeld() {
    struct Plant {
        float lag_s, share, steepest;
    };
    const float pitch_limit = KIN_CONFIG_SPOTMICRO_ESP32_MINI.max_pitch;
    for (const float dt : {0.01f, 0.02f}) {
        for (const Plant plant : {Plant {0, 1, 20}, Plant {0.05f, 1, 18}, Plant {0.1f, 0.8f, 14}, Plant {0.15f, 0.7f, 12}}) {
            for (float roll = -plant.steepest; roll <= plant.steepest; roll += 1) {
                Slope slope(roll, 0.6f * roll);
                slope.lag_s = plant.lag_s;
                slope.share = plant.share;
                bool held = false;
                for (int i = 0; i < static_cast<int>(12 / dt); i++) {
                    slope.run(dt, dt);
                    held |= slope.stand.held();
                }
                CHECK(!held);
                CHECK(std::fabs(slope.imu().rpy[0]) < 1.55f * DEG && std::fabs(slope.imu().rpy[1]) < 1.55f * DEG);
            }
            // Each within the reach of the body that follows short of the way.
            for (const float tilt : {-0.5f, -0.25f, 0.25f}) {
                Slope slope(0, 4);
                slope.lag_s = plant.lag_s;
                slope.share = plant.share;
                slope.run(4, dt);
                CommandMsg cmd {};
                cmd.ry = tilt;
                cmd.h = 0.5f;
                slope.stand.handleCommand(cmd);
                bool held = false;
                for (int i = 0; i < static_cast<int>(12 / dt); i++) {
                    slope.run(dt, dt);
                    held |= slope.stand.held();
                }
                CHECK(!held);
                CHECK(std::fabs(-slope.imu().rpy[1] / DEG - tilt * pitch_limit) < 1.55f);
            }
        }
    }
}

int main() {
    aRobotTiltedLeftSideUpRollsItsBodyBack();
    aRobotTiltedNoseDownLiftsItsNose();
    aSlopeIsLevelledToTheDeadbandWithoutOvershoot();
    aCommandedTiltIsHeldToTheDeadband();
    aSlopeBeyondTheLimitDoesNotWindTheIntegralUp();
    aStateTakingOverStartsWithoutTheIntegral();
    aLongGapBetweenTicksDoesNotKickTheIntegral();
    theCompensationHoldsUntilTheTakeoverHasSettled();
    aTiltDuringTheRiseLeavesNothingBehind();
    aLiftedRobotsLegsStopDrifting();
    aLiftedRobotsIMUNoiseDoesNotPassForTheBodyFollowing();
    aRobotLiftedOffASlopeBleedsItsIntegral();
    aRobotPutDownAfterBeingHeldLevelsLikeAFreshOne();
    anErrorInsideTheDeadbandDoesNotIntegrate();
    onTheFloorTheIntegralIsNeverHeld();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
