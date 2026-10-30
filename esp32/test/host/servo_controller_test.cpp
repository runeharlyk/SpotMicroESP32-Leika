// Host test of ServoController's channel routing against the register-serving I2C fake.
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>
#include <peripherals/servo_controller.h>

namespace FileSystem {
bool mkdirRecursive(const char *) { return true; }
bool replaceFile(const char *, const char *) { return false; }
} // namespace FileSystem

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

// The PCA9685 at 0x40 keeps each channel's off count in registers 0x08 + 4 * channel (low) and 0x09 + 4 * channel.
static uint16_t offCount(uint32_t channel) {
    auto &chip = fake_i2c::registers[0x40];
    return chip[0x08 + 4 * channel] | (chip[0x09 + 4 * channel] << 8);
}

// Bit 4 of a channel's off-count high register holds it fully off.
static bool fullyOff(uint32_t channel) { return fake_i2c::registers[0x40][0x09 + 4 * channel] & 0x10; }

static const uint32_t REVERSED[12] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4};

static void wireReversed(ServoController &controller) {
    controller.useJointModel(&JOINT_MODEL_SPOTMICRO_ESP32);
    controller.updateWithoutPropagation([](ServoSettings &settings) {
        settings = ServoSettings_defaults();
        settings.channels_count = 12;
        for (int i = 0; i < 12; i++) settings.channels[i] = REVERSED[i];
        return StateUpdateResult::CHANGED;
    });
}

static void allServosMeansEveryMappedChannel() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    controller.setServoPWM(-1, 300);
    for (uint32_t channel = 4; channel < 16; channel++) CHECK(offCount(channel) == 300);
    for (uint32_t channel = 0; channel < 4; channel++) CHECK(offCount(channel) == 0);
    controller.setServoPWM(2, 250);
    CHECK(offCount(2) == 250);
    I2CBus::instance().end();
}

static void eachJointsAngleReachesItsChannel() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    CHECK(controller.calculatePWM(0.01f).ok);
    for (size_t joint = 0; joint < 12; joint++) CHECK(offCount(REVERSED[joint]) == controller.outputPwm()[joint]);
    for (uint32_t channel = 0; channel < 4; channel++) CHECK(fullyOff(channel));
    I2CBus::instance().end();
}

// The joints move toward their targets no faster than the servos can, and a stalled tick (a long dt) does not
// license a jump.
static void theJointsMoveNoFasterThanTheServos() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    float start[12], targets[12];
    std::copy(controller.outputAngles(), controller.outputAngles() + 12, start);
    // A stance inside every joint's travel, at least 20 degrees from where the joints start.
    const float stance[3] = {20, -40, 60};
    for (int i = 0; i < 12; i++) targets[i] = stance[i % 3] * JOINT_DIRECTION[i];
    controller.setAngles(targets);
    CHECK(controller.calculatePWM(0.01f).ok);
    for (int i = 0; i < 12; i++) CHECK(std::fabs(std::fabs(controller.outputAngles()[i] - start[i]) - 7.2f) < 1e-3f);
    std::copy(controller.outputAngles(), controller.outputAngles() + 12, start);
    CHECK(controller.calculatePWM(1.0f).ok);
    for (int i = 0; i < 12; i++)
        CHECK(std::fabs(controller.outputAngles()[i] - start[i]) <= SERVO_MAX_SPEED_DEG_S * ServoController::MAX_TICK_S + 1e-3f);
    I2CBus::instance().end();
}

// A supply saved through the settings slows the joints from the next tick, without a restart, and the walk reads the
// same limit.
static void aSavedSupplySlowsTheJointsAtOnce() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    CHECK(controller.speedLimit() == SERVO_MAX_SPEED_DEG_S);
    ServoSettings save = ServoSettings_defaults();
    save.supply_voltage = 4.8f;
    CHECK(controller.protoHandler.update(save) == StateUpdateResult::CHANGED);
    CHECK(controller.speedLimit() == servoSpeedLimit(4.8f));
    float start[12], targets[12];
    std::copy(controller.outputAngles(), controller.outputAngles() + 12, start);
    const float stance[3] = {20, -40, 60};
    for (int i = 0; i < 12; i++) targets[i] = stance[i % 3] * JOINT_DIRECTION[i];
    controller.setAngles(targets);
    CHECK(controller.calculatePWM(0.01f).ok);
    const float step = servoSpeedLimit(4.8f) * 0.01f;
    CHECK(step < 4.5f);
    for (int i = 0; i < 12; i++) CHECK(std::fabs(std::fabs(controller.outputAngles()[i] - start[i]) - step) < 1e-3f);
    ServoSettings reply = api_ServoSettings_init_zero;
    controller.protoHandler.read(reply);
    CHECK(reply.supply_voltage == 4.8f);
    I2CBus::instance().end();
}

// Where the joints settle after long enough to reach their targets, in the IK convention.
static void settle(ServoController &controller, const float ik[3], float settled[12]) {
    float targets[12];
    for (int i = 0; i < 12; i++) targets[i] = ik[i % 3] * JOINT_DIRECTION[i];
    controller.setAngles(targets);
    for (int tick = 0; tick < 100; tick++) controller.calculatePWM(0.02f);
    for (int i = 0; i < 12; i++) settled[i] = controller.outputAngles()[i] * JOINT_DIRECTION[i];
}

// Whatever asks for it, a joint goes no further than its variant's travel, on every leg alike, and a target inside
// the travel passes as it is.
static void aTargetPastTheTravelIsHeldAtItsEnd() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    float settled[12];
    const float beyond[3] = {-120, 80, 170};
    settle(controller, beyond, settled);
    const JointRange *travel = JOINT_MODEL_SPOTMICRO_ESP32.travel;
    for (int i = 0; i < 12; i += 3) {
        CHECK(std::fabs(settled[i] - travel[0].min) < 1e-3f);
        CHECK(std::fabs(settled[i + 1] - travel[1].max) < 1e-3f);
        CHECK(std::fabs(settled[i + 2] - travel[2].max) < 1e-3f);
    }
    const float inside[3] = {-30, -60, 120};
    settle(controller, inside, settled);
    for (int i = 0; i < 12; i++) CHECK(std::fabs(settled[i] - inside[i % 3]) < 1e-3f);
    // The Pico's knee folds further than the full-size robot's.
    controller.useJointModel(&JOINT_MODEL_SPOTMICRO_ESP32_MINI);
    settle(controller, beyond, settled);
    for (int i = 2; i < 12; i += 3) CHECK(std::fabs(settled[i] - JOINT_MODEL_SPOTMICRO_ESP32_MINI.travel[2].max) < 1e-3f);
    I2CBus::instance().end();
}

// Bit 4 of MODE1 holds the chip asleep, every output off.
static bool asleep() { return fake_i2c::registers[0x40][0x00] & 0x10; }

// A Pico driven with the Leika's joint model would push its mirrored knees against their stops.
static void withoutAVariantTheServosStayAsleep() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    fake_i2c::registers[0x40][0x00] = 0x10;
    static ServoController controller;
    controller.activate();
    CHECK(asleep());
    controller.setMode(SERVO_CONTROL_STATE::ANGLE);
    const ServoWrite write = controller.update(0.01f);
    CHECK(!write.attempted);
    for (uint32_t channel = 0; channel < 16; channel++) CHECK(offCount(channel) == 0);
    ServoSettings reply = api_ServoSettings_init_zero;
    controller.protoHandler.read(reply);
    CHECK(!reply.has_model);
    I2CBus::instance().end();
}

static void withAVariantActivatingWakesTheServos() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    fake_i2c::registers[0x40][0x00] = 0x10;
    static ServoController controller;
    controller.useJointModel(&JOINT_MODEL_SPOTMICRO_ESP32_MINI);
    controller.activate();
    CHECK(!asleep());
    CHECK(controller.update(0.01f).attempted);
    ServoSettings reply = api_ServoSettings_init_zero;
    controller.protoHandler.read(reply);
    CHECK(reply.has_model && reply.model.center_angle[2] == JOINT_MODEL_SPOTMICRO_ESP32_MINI.center_angle[2]);
    I2CBus::instance().end();
}

// A switched variant drives the servos through its own joint model and reports that one.
static void aSwitchedJointModelIsUsedAndReported() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);  // also the Leika's joint model
    CHECK(controller.calculatePWM(0.01f).ok);
    const uint16_t leikaKnee = controller.outputPwm()[2];
    controller.useJointModel(&JOINT_MODEL_SPOTMICRO_ESP32_MINI);
    CHECK(controller.calculatePWM(0.01f).ok);
    CHECK(controller.outputPwm()[2] != leikaKnee);
    ServoSettings reply = api_ServoSettings_init_zero;
    controller.protoHandler.read(reply);
    CHECK(reply.model.direction[0] == JOINT_MODEL_SPOTMICRO_ESP32_MINI.direction[0]);
    I2CBus::instance().end();
}

// One 10 ms control tick: the controller's write, as the control task makes it.
static ServoWrite tick(ServoController &controller) {
    fake_timer::nowUs += 10000;
    return controller.update(0.01f);
}

// A dropped board fails three writes, then is tried twice a second; every tick in between reports its write not ok.
static void aBoardThatStopsAnsweringIsTriedTwiceASecond() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    controller.activate();
    CHECK(tick(controller).ok);
    fake_i2c::absent = {0x40};
    fake_i2c::attempts.clear();
    int attempted = 0, ok = 0;
    // 1.5 s of ticks.
    for (int i = 0; i < 150; i++) {
        const ServoWrite write = tick(controller);
        attempted += write.attempted;
        ok += write.ok;
    }
    // Three in a row, then one 0.5 s after the last and one 0.5 s after that.
    CHECK(attempted == 5);
    CHECK(fake_i2c::attempts[0x40] == 5);
    CHECK(ok == 0);

    fake_i2c::absent.clear();
    int ticksUntilOk = 1;
    while (!tick(controller).ok && ticksUntilOk < 100) ticksUntilOk++;
    CHECK(ticksUntilOk <= 50);
    for (int i = 0; i < 10; i++) CHECK(tick(controller).ok);
    I2CBus::instance().end();
}

// The servo page's switch on a deactivated robot: the board wakes, but no servo moves until the page sets a PWM, where
// waking in ANGLE drove every servo to the angles the motion held before it was deactivated.
static void theServoPageWakesTheServosWithoutDrivingThem() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    controller.activate(SERVO_CONTROL_STATE::PWM);
    CHECK(!asleep());
    fake_i2c::written.clear();
    CHECK(!tick(controller).attempted);
    CHECK(fake_i2c::written.empty());
    controller.setServoPWM(REVERSED[2], 300);
    CHECK(offCount(REVERSED[2]) == 300);
    CHECK(!tick(controller).attempted);
    CHECK(offCount(REVERSED[2]) == 300);
    I2CBus::instance().end();
}

// A mode taken after the servo page woke the board drives the servos from the motion again.
static void aModeAfterTheServoPageDrivesTheServos() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    controller.activate(SERVO_CONTROL_STATE::PWM);
    controller.activate();
    CHECK(tick(controller).attempted);
    I2CBus::instance().end();
}

// A tick's write reports its burst's own time on the bus, not that of the transfers that start a board again after it.
static void aWriteReportsItsBurstsTimeOnTheBus() {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    static ServoController controller;
    wireReversed(controller);
    controller.activate();
    fake_i2c::transferUs = 1100;
    const ServoWrite write = tick(controller);
    CHECK(write.ok && write.bus.transferUs == 1100 && write.bus.waitUs == 0);
    fake_i2c::absent = {0x40};
    for (int i = 0; i < 3; i++) CHECK(!tick(controller).ok);
    fake_i2c::registers[0x40] = {};  // lost power: it answers asleep, without auto-increment
    fake_i2c::absent.clear();
    ServoWrite restarted;
    while (!(restarted = tick(controller)).ok && fake_timer::nowUs < 100000000) {}
    CHECK(fake_i2c::registers[0x40][0x00] & 0x20);
    CHECK(restarted.bus.transferUs == 1100);
    I2CBus::instance().end();
}

// The PCA9685 at 0x40 as its outputs see it, fed every register write that lands on it: without auto-increment a burst
// lands in its first register alone, a write to ALL_LED_OFF_H loads every channel's LEDn_OFF_H, and a chip that wakes
// restarts each channel with the pulse its registers hold then.
struct Pca9685Outputs {
    std::array<uint8_t, 256> chip {};
    std::array<uint16_t, 16> wokeWith {};  // the pulses of the last wake
    int sleeps = 0;
    int allOffs = 0;

    // The power-on registers, in the model and the fake alike: asleep with all-call, no auto-increment, the default
    // prescale (200 Hz at 27 MHz) and every channel fully off.
    void powerOn() {
        chip = {};
        chip[0x00] = 0x11;
        chip[0xFE] = 0x1E;
        for (int channel = 0; channel < 16; channel++) chip[0x09 + 4 * channel] = 0x10;
        fake_i2c::registers[0x40] = chip;
    }

    void land(const std::vector<uint8_t> &sent) {
        const bool autoIncrement = chip[0x00] & 0x20;
        for (size_t i = 1; i < sent.size(); i++)
            store(static_cast<uint8_t>(autoIncrement ? sent[0] + i - 1 : sent[0]), sent[i]);
    }

    void store(uint8_t reg, uint8_t value) {
        if (reg == 0xFD) {
            allOffs++;
            for (int channel = 0; channel < 16; channel++) chip[0x09 + 4 * channel] = value;
        }
        if (reg == 0x00) {
            const bool wasAsleep = chip[0x00] & 0x10, sleepsNow = value & 0x10;
            if (wasAsleep && !sleepsNow) wokeWith = pulses();
            if (!wasAsleep && sleepsNow) sleeps++;
        }
        chip[reg] = value;
    }

    // Each channel's off count, 0 while it is held fully off.
    std::array<uint16_t, 16> pulses() const {
        std::array<uint16_t, 16> pulse {};
        for (int channel = 0; channel < 16; channel++) {
            const uint8_t high = chip[0x09 + 4 * channel];
            pulse[channel] = high & 0x10 ? 0 : (high & 0x0F) << 8 | chip[0x08 + 4 * channel];
        }
        return pulse;
    }

    bool awake() const { return !(chip[0x00] & 0x10); }
    uint8_t prescale() const { return chip[0xFE]; }
    bool autoIncrement() const { return chip[0x00] & 0x20; }
};

static Pca9685Outputs outputs;

// Every write that reaches the board lands in `outputs`; `lose` picks transfers a glitch on the bus loses instead.
static void watchTheBoard(std::function<bool(const std::vector<uint8_t> &sent, bool reads)> lose = nullptr) {
    fake_i2c::acknowledged = [lose](uint8_t, const std::vector<uint8_t> &sent, bool reads) {
        if (lose && lose(sent, reads)) return false;
        if (!reads) outputs.land(sent);
        return true;
    };
}

// The control task's start, with the servo supply on or off: the board's registers as at power-on, watched from then.
static void boot(ServoController &controller, bool boardPowered) {
    fake_i2c::reset();
    I2CBus::instance().begin(21, 22);
    outputs = {};
    outputs.powerOn();
    watchTheBoard();
    if (!boardPowered) fake_i2c::absent = {0x40};
    controller.begin();
    wireReversed(controller);
}

static bool holdThePose(const std::array<uint16_t, 16> &pulses, const ServoController &controller) {
    for (size_t joint = 0; joint < 12; joint++)
        if (pulses[REVERSED[joint]] != controller.outputPwm()[joint]) return false;
    return true;
}

static bool allOff(const std::array<uint16_t, 16> &pulses) {
    for (uint16_t pulse : pulses)
        if (pulse) return false;
    return true;
}

// A board that lost power answers again asleep, at its power-on frequency and without auto-increment, so the write
// that reached it landed in one register: it is started again, with the pose in its channels before it wakes.
static void aBoardThatLostPowerIsStartedAgainWithThePose() {
    static ServoController controller;
    boot(controller, true);
    controller.activate();
    CHECK(tick(controller).ok);
    fake_i2c::absent = {0x40};
    for (int i = 0; i < 3; i++) CHECK(!tick(controller).ok);
    outputs.powerOn();
    fake_i2c::absent.clear();
    while (!tick(controller).ok && fake_timer::nowUs < 100000000) {}
    CHECK(outputs.awake());
    CHECK(outputs.autoIncrement());
    CHECK(outputs.prescale() == 131);
    CHECK(holdThePose(outputs.wokeWith, controller));
    CHECK(tick(controller).ok);
    CHECK(holdThePose(outputs.pulses(), controller));
    I2CBus::instance().end();
}

// The servo supply switched on after the ESP32 booted: the board, which did not answer at boot, is started when it
// first answers, though no write to it ever failed, rather than driven at its power-on 200 Hz.
static void aBoardWithoutPowerAtBootIsStartedWhenItFirstAnswers() {
    static ServoController controller;
    boot(controller, false);
    CHECK(!controller.detected());
    fake_i2c::absent.clear();
    controller.activate();
    CHECK(tick(controller).ok);
    CHECK(outputs.awake());
    CHECK(outputs.autoIncrement());
    CHECK(outputs.prescale() == 131);
    CHECK(holdThePose(outputs.pulses(), controller));
    CHECK(controller.detected());
    I2CBus::instance().end();
}

// The same on the servo page: a PWM set there reaches a started board.
static void theServoPageStartsABoardWithoutPowerAtBoot() {
    static ServoController controller;
    boot(controller, false);
    fake_i2c::absent.clear();
    controller.activate(SERVO_CONTROL_STATE::PWM);
    tick(controller);
    controller.setServoPWM(REVERSED[2], 300);
    CHECK(outputs.awake());
    CHECK(outputs.autoIncrement());
    CHECK(outputs.prescale() == 131);
    CHECK(outputs.pulses()[REVERSED[2]] == 300);
    I2CBus::instance().end();
}

// A board put to sleep holds its pose and restarts it as it wakes, so it wakes only after its all-off has reached it.
static void anActivationWakesEveryChannelOff() {
    static ServoController controller;
    boot(controller, true);
    controller.activate();
    CHECK(tick(controller).ok);
    CHECK(!allOff(outputs.pulses()));
    controller.deactivate();
    controller.activate();
    CHECK(outputs.awake());
    CHECK(allOff(outputs.wokeWith));
    I2CBus::instance().end();
}

// An activation whose all-off a glitch on the bus loses leaves the board asleep, where waking it would drive every servo
// back to the pose from before the deactivation; the tick that cannot wake it either reports a failed write, and the
// next one wakes it with every channel off before its own pose.
static void anActivationWhoseAllOffIsLostLeavesTheBoardAsleep() {
    static ServoController controller;
    boot(controller, true);
    controller.activate();
    CHECK(tick(controller).ok);
    controller.deactivate();
    int lost = 0;
    watchTheBoard([&](const std::vector<uint8_t> &sent, bool reads) { return !reads && sent[0] == 0xFD && lost++ < 2; });
    controller.activate();
    CHECK(!outputs.awake());
    const ServoWrite retried = tick(controller);
    CHECK(retried.attempted && !retried.ok);
    CHECK(!outputs.awake());
    CHECK(tick(controller).ok);
    CHECK(lost == 3);
    CHECK(outputs.awake());
    CHECK(allOff(outputs.wokeWith));
    CHECK(holdThePose(outputs.pulses(), controller));
    I2CBus::instance().end();
}

// The servo page's switch with its all-off lost: the board stays asleep, and a later tick wakes it limp.
static void theServoPageWakesABoardWhoseAllOffWasLostLimp() {
    static ServoController controller;
    boot(controller, true);
    controller.activate();
    CHECK(tick(controller).ok);
    controller.deactivate();
    bool lost = false;
    watchTheBoard([&](const std::vector<uint8_t> &sent, bool reads) {
        if (reads || sent[0] != 0xFD || lost) return false;
        return lost = true;
    });
    controller.activate(SERVO_CONTROL_STATE::PWM);
    CHECK(lost);
    CHECK(!outputs.awake());
    tick(controller);
    CHECK(outputs.awake());
    CHECK(allOff(outputs.wokeWith));
    I2CBus::instance().end();
}

// A loose connector: the board kept its power and registers. A glitch on the read that asks whether it lost power says
// nothing either way, so the board is not started again, which would leave every servo limp for a tick.
static void aBoardWhoseModeReadIsLostIsNotStartedAgain() {
    static ServoController controller;
    boot(controller, true);
    controller.activate();
    CHECK(tick(controller).ok);
    fake_i2c::absent = {0x40};
    for (int i = 0; i < 3; i++) CHECK(!tick(controller).ok);
    fake_i2c::absent.clear();
    const int sleeps = outputs.sleeps, allOffs = outputs.allOffs;
    bool lost = false;
    watchTheBoard([&](const std::vector<uint8_t> &sent, bool reads) {
        if (!reads || sent[0] != 0x00 || lost) return false;
        return lost = true;
    });
    while (!tick(controller).ok && fake_timer::nowUs < 100000000) {}
    CHECK(lost);
    CHECK(tick(controller).ok);
    CHECK(outputs.sleeps == sleeps);
    CHECK(outputs.allOffs == allOffs);
    CHECK(holdThePose(outputs.pulses(), controller));
    I2CBus::instance().end();
}

int main() {
    theServoPageWakesTheServosWithoutDrivingThem();
    aModeAfterTheServoPageDrivesTheServos();
    aBoardThatStopsAnsweringIsTriedTwiceASecond();
    aBoardThatLostPowerIsStartedAgainWithThePose();
    aBoardWithoutPowerAtBootIsStartedWhenItFirstAnswers();
    theServoPageStartsABoardWithoutPowerAtBoot();
    anActivationWakesEveryChannelOff();
    anActivationWhoseAllOffIsLostLeavesTheBoardAsleep();
    theServoPageWakesABoardWhoseAllOffWasLostLimp();
    aBoardWhoseModeReadIsLostIsNotStartedAgain();
    aWriteReportsItsBurstsTimeOnTheBus();
    aSwitchedJointModelIsUsedAndReported();
    withoutAVariantTheServosStayAsleep();
    withAVariantActivatingWakesTheServos();
    allServosMeansEveryMappedChannel();
    eachJointsAngleReachesItsChannel();
    theJointsMoveNoFasterThanTheServos();
    aSavedSupplySlowsTheJointsAtOnce();
    aTargetPastTheTravelIsHeldAtItsEnd();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
