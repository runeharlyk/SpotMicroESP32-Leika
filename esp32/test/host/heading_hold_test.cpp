// Host test of the heading hold of a walk driven by the sticks (heading_hold.h): the controller alone, then through
// MotionService on a floor that turns the Pico where its feet do not. Built and run by test_host_programs.py.
#include <cmath>
#include <cstdio>
#include <heading_hold.h>
#include <motion.h>
#include <variant.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(actual, expected, tolerance)                                                              \
    do {                                                                                                     \
        const double a = (actual), e = (expected);                                                           \
        if (!(std::fabs(a - e) <= (tolerance))) {                                                            \
            std::printf("FAIL %s:%d: %s = %.6f, expected %.6f +- %.6f\n", __FILE__, __LINE__, #actual, a, e, \
                        static_cast<double>(tolerance));                                                     \
            failures++;                                                                                      \
        }                                                                                                    \
    } while (0)

constexpr float DT = 0.01f;
constexpr float DEG = static_cast<float>(M_PI) / 180.0f;
constexpr int SETTLE_TICKS = static_cast<int>(HeadingHold::SETTLE_S / DT) + 1;

// The turn stick for one tick of a walk whose client asks for the hold.
static float walked(HeadingHold &hold, float turned, float lx = 0, float ly = 0.5f, float rx = 0) {
    return hold.update(lx, ly, rx, true, turned, DT);
}

static HeadingHold held() {
    HeadingHold hold;
    for (int i = 0; i < SETTLE_TICKS; i++) walked(hold, 0);
    return hold;
}

// A turn stick let go leaves the robot turning on, so a heading taken at once would be the turn's and not the walk's.
static void theHeadingIsTakenOnceTheTurnStickHasSettled() {
    HeadingHold hold;
    for (int i = 0; i < SETTLE_TICKS - 1; i++) CHECK(walked(hold, 2 * DEG) == 0);
    walked(hold, 0);
    CHECK(walked(hold, 0) == 0);
    CHECK(walked(hold, 10 * DEG) < 0); // turned on anticlockwise: +rx is anticlockwise
}

static void itSteersAgainstTheErrorByTheGoalsLaw() {
    HeadingHold hold = held();
    CHECK(walked(hold, 0.9f * HeadingHold::DEADBAND_RAD) == 0);
    CHECK_NEAR(walked(hold, 0.05f - 0.9f * HeadingHold::DEADBAND_RAD), -0.05f * GoalController::HEADING_GAIN, 1e-5f);
    CHECK_NEAR(walked(hold, -0.1f), 0.05f * GoalController::HEADING_GAIN, 1e-5f);
    CHECK_NEAR(walked(hold, 5), -GoalController::HEADING_STICK_MAX, 1e-5f);
}

// The next walk takes its own heading, rather than turning the robot back to where it once faced.
static void aTurnAStopOrNoHoldLetsTheHeadingGo() {
    struct Case {
        float ly, rx;
        bool asked;
    };
    for (const Case &c : {Case {0.5f, 0.4f, true}, Case {0, 0, true}, Case {0.5f, 0, false}}) {
        HeadingHold hold = held();
        CHECK(hold.update(0, c.ly, c.rx, c.asked, 0.5f, DT) == 0);
        for (int i = 0; i < SETTLE_TICKS + 1; i++) CHECK(walked(hold, 0) == 0);
        CHECK(walked(hold, 0.1f) < 0);
    }
}

static void aSidewaysWalkIsHeldAsAForwardOne() {
    HeadingHold hold;
    for (int i = 0; i < SETTLE_TICKS; i++) walked(hold, 0, -0.5f, 0);
    CHECK(walked(hold, 0.1f, -0.5f, 0) < 0);
}

// A Pico whose floor turns it `drift` rad/s anticlockwise, seen by its gyro alone, for as long as it walks.
struct Rig {
    MotionService motion;
    float drift;
    float gyroYaw = 0, feetYaw = 0;

    explicit Rig(float drift) : drift(drift) {
        motion.useConfig(&KIN_CONFIG_SPOTMICRO_ESP32_MINI);
        motion.begin();
        motion.inbox.postMode(socket_message_ModesEnum_STAND);
        run(1);
        motion.inbox.postMode(socket_message_ModesEnum_WALK);
    }

    void tick() {
        fake_timer::nowUs += 10000;
        const float feet = motion.odometry().kinematicYaw;
        gyroYaw += std::remainder(feet - feetYaw, 2 * static_cast<float>(M_PI));
        feetYaw = feet;
        if (motion.mode() == socket_message_ModesEnum_WALK) gyroYaw += drift * DT;
        ImuSample imu;
        imu.t_us = fake_timer::nowUs;
        imu.valid = ImuValid::GYRO;
        imu.gyroYaw = gyroYaw;
        motion.update(imu, eGestureNone);
    }

    void resetOdometry() {
        motion.resetOdometry();
        feetYaw = 0;
    }

    void run(float seconds) {
        for (int i = 0; i < std::lround(seconds / DT); i++) tick();
    }

    void sticks(float ly, float rx, bool hold) {
        socket_message_ControllerData data = socket_message_ControllerData_init_zero;
        data.has_left = data.has_right = true;
        data.left.y = ly;
        data.right.x = rx;
        data.height = 0.5f;
        data.speed = 0.5f;
        data.s1 = 0.5f;
        data.hold_heading = hold;
        motion.inbox.postInput(data, fake_timer::nowUs / 1000, fake_timer::nowUs);
        tick();
    }

    // Sends the sticks ten times a second, as the app does while they are off centre.
    void walk(float ly, float rx, bool hold, float seconds) {
        for (int i = 0; i < std::lround(seconds * 10); i++) {
            sticks(ly, rx, hold);
            run(0.09f);
        }
    }
};

static float turnedWalking(bool hold) {
    Rig rig(0.05f);
    rig.walk(0.6f, 0, hold, 1);
    const float start = rig.motion.odometry().yaw;
    rig.walk(0.6f, 0, hold, 10);
    return rig.motion.odometry().yaw - start;
}

static void aWalkOnADriftingFloorKeepsItsHeadingOnlyWithTheHold() {
    const float loose = turnedWalking(false), held = turnedWalking(true);
    std::printf("10 s on a floor turning 0.05 rad/s: %.1f degrees without the hold, %.1f with it\n", loose / DEG,
                held / DEG);
    CHECK(loose > 20 * DEG);
    CHECK(std::fabs(held) < 3 * DEG);
}

// AUTO picks the crawl or the trot by the larger of the stroke and the turn, and stops the walk to swap them: a
// correction longer than the walk stick would do that to a slow walk.
static void aSlowWalkUnderAutoKeepsItsGait() {
    Rig rig(0);
    rig.motion.inbox.postGait(socket_message_WalkGaits_AUTO);
    rig.walk(0.15f, 0, true, 3);
    CHECK(rig.motion.walkedGait() == socket_message_WalkGaits_CRAWL);
    rig.gyroYaw += 0.4f; // knocked round, further than the largest correction answers to
    for (int i = 0; i < 40; i++) {
        rig.walk(0.15f, 0, true, 0.1f);
        CHECK(rig.motion.walkedGait() == socket_message_WalkGaits_CRAWL);
    }
}

// The client's sticks stay its own in the telemetry and for the dead-man stop.
static void theHoldLeavesTheClientsSticksAlone() {
    Rig rig(0.05f);
    rig.walk(0.6f, 0, true, 5);
    CHECK(rig.motion.currentCommand().rx == 0);
}

static void resettingTheOdometryDoesNotTurnTheRobot() {
    Rig rig(0);
    rig.walk(0.6f, 0.5f, true, 3); // faces well away from where the odometry started
    CHECK(std::fabs(rig.motion.odometry().yaw) > 20 * DEG);
    rig.walk(0.6f, 0, true, 1);
    rig.resetOdometry();
    rig.walk(0.6f, 0, true, 3);
    CHECK_NEAR(rig.motion.odometry().yaw, 0, 2 * DEG);
}

// A goal holds the heading itself: the hold's last correction, left on, would turn it off its line.
static void aGoalTakesOverFromTheHold() {
    Rig rig(0.05f);
    rig.walk(0.6f, 0, true, 5);
    rig.drift = 0;
    const float start = rig.motion.odometry().yaw;
    rig.motion.inbox.postGoal({0.3f, 0, 0, 0.5f});
    rig.tick();
    for (int i = 0; i < 1000 && rig.motion.goalStatus().state == GoalState::RUNNING; i++) rig.tick();
    CHECK(rig.motion.goalStatus().state == GoalState::REACHED);
    std::printf("a goal after a held walk ends %.2f degrees off its heading\n",
                (rig.motion.odometry().yaw - start) / DEG);
    CHECK_NEAR(rig.motion.odometry().yaw, start, 1 * DEG);
}

static void aTurnUnderTheHoldTurnsAsWithoutIt() {
    float turned[2];
    for (bool hold : {false, true}) {
        Rig rig(0);
        rig.walk(0.6f, 0.5f, hold, 3);
        turned[hold] = rig.motion.odometry().yaw;
    }
    CHECK_NEAR(turned[1], turned[0], 1e-4);
}

int main() {
    theHeadingIsTakenOnceTheTurnStickHasSettled();
    itSteersAgainstTheErrorByTheGoalsLaw();
    aTurnAStopOrNoHoldLetsTheHeadingGo();
    aSidewaysWalkIsHeldAsAForwardOne();
    aSlowWalkUnderAutoKeepsItsGait();
    aWalkOnADriftingFloorKeepsItsHeadingOnlyWithTheHold();
    theHoldLeavesTheClientsSticksAlone();
    resettingTheOdometryDoesNotTurnTheRobot();
    aGoalTakesOverFromTheHold();
    aTurnUnderTheHoldTurnsAsWithoutIt();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
