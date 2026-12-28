// Host test of motion_states/walk_state.h, built and run by test_host_programs.py.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <variant.h>
// The test reads the gait phase to know which feet are on the ground.
#define private public
#include <motion_states/walk_state.h>
#undef private

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

constexpr float DT = 0.01f;

struct StanceHeights {
    float highest = -INFINITY;   // the highest a stance foot stood above its standing height, m
    float deepestLiftOff = 0.0f; // the furthest from standing height a foot left the ground at, m
};

// Walks steadily on `lx`, `ly` and watches each foot's height while the gait has it on the ground.
static StanceHeights stanceHeights(const KinConfig &config, float lx, float ly) {
    WalkState walk;
    walk.configure(config);
    MotionState &state = walk;
    body_state_t body;
    body.ym = config.default_body_height;
    body.updateFeet(config.default_feet_positions);
    state.begin();
    state.handleCommand({lx, ly, 0, 0, 0.5f, 0.5f, 0.5f});
    for (int i = 0; i < 300; i++) state.step(body, DT);

    StanceHeights heights;
    bool wasStance[4] = {false, false, false, false};
    float lastStanceHeight[4] = {0, 0, 0, 0};
    for (int i = 0; i < 400; i++) {
        state.step(body, DT);
        for (int leg = 0; leg < 4; leg++) {
            const bool stance = std::fmod(walk.phase_time + walk.phase_offset[leg], 1.0f) <= walk.stand_offset;
            const float height = body.feet[leg][1] - config.default_feet_positions[leg][1];
            if (stance) {
                heights.highest = std::max(heights.highest, height);
                lastStanceHeight[leg] = height;
            } else if (wasStance[leg]) {
                heights.deepestLiftOff = std::max(heights.deepestLiftOff, std::fabs(lastStanceHeight[leg]));
            }
            wasStance[leg] = stance;
        }
    }
    return heights;
}

// The stance sinks the foot along its stroke and levels it at both ends, so lift-off meets the swing without a jump.
// Measured along x + z instead of along the stroke, one diagonal lifted the foot above its standing height at the ends
// of the stance, and the other kept it sunk to lift-off and dropped it there.
static void aStanceFootStaysDownAndLiftsOffLevelInEveryDirection() {
    const KinematicsVariant variants[] = {socket_message_KinematicsVariant_SPOTMICRO_ESP32,
                                          socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI,
                                          socket_message_KinematicsVariant_SPOTMICRO_YERTLE};
    const float d = 0.70710678f;
    const float directions[][2] = {{0, 1}, {-1, 0}, {d, d}, {-d, d}, {d, -d}, {-d, -d}};
    for (KinematicsVariant variant : variants) {
        const KinConfig &config = *kinConfigFor(variant);
        const float depth = config.default_step_depth;
        for (const auto &direction : directions) {
            const StanceHeights heights = stanceHeights(config, direction[0], direction[1]);
            const bool down = heights.highest <= 1e-6f;
            const bool level = heights.deepestLiftOff <= 0.2f * depth;
            if (!down || !level)
                std::printf("%s lx=%.2f ly=%.2f: stance up to %.2f mm above standing, lift-off %.2f mm from level\n",
                            variantName(variant), direction[0], direction[1], heights.highest * 1000.0f,
                            heights.deepestLiftOff * 1000.0f);
            CHECK(down);
            CHECK(level);
        }
    }
}

// The bands: the crawl up to its full stroke, 0.22 of the trot's top speed, the trot above, and the trot holds its band
// 0.06 further down.
static void autoPicksTheGaitBySpeedWithHysteresis() {
    CHECK(std::fabs(AUTO_CRAWL_MAX - 0.2206f) < 0.0001f);
    CHECK(selectAutoGait(0.0f, WALK_GAIT::TROT) == WALK_GAIT::CRAWL);
    CHECK(selectAutoGait(0.15f, WALK_GAIT::TROT) == WALK_GAIT::CRAWL);
    CHECK(selectAutoGait(0.17f, WALK_GAIT::TROT) == WALK_GAIT::TROT);
    CHECK(selectAutoGait(AUTO_CRAWL_MAX, WALK_GAIT::CRAWL) == WALK_GAIT::CRAWL);
    CHECK(selectAutoGait(0.23f, WALK_GAIT::CRAWL) == WALK_GAIT::TROT);
    CHECK(selectAutoGait(1.0f, WALK_GAIT::CRAWL) == WALK_GAIT::TROT);
    // Between the bands' edges the gait in force stays.
    for (const float demand : {0.17f, 0.19f, 0.22f}) {
        CHECK(selectAutoGait(demand, WALK_GAIT::CRAWL) == WALK_GAIT::CRAWL);
        CHECK(selectAutoGait(demand, WALK_GAIT::TROT) == WALK_GAIT::TROT);
    }
}

constexpr KinematicsVariant VARIANTS[] = {socket_message_KinematicsVariant_SPOTMICRO_ESP32,
                                          socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI,
                                          socket_message_KinematicsVariant_SPOTMICRO_YERTLE};

// A WalkState in AUTO, with the per-tick foot travel and the schedule swaps it made.
struct AutoWalker {
    const KinConfig &config;
    WalkState walk;
    body_state_t body;
    int swaps = 0;
    bool swappedWithAFootUp = false;
    float worstFootStep = 0;  // m in one tick, any foot, any axis
    float worstSwapSlide = 0; // m in one tick, two feet planted since a swap apart or together, for 0.1 s after it
    float slowest = INFINITY; // the body's commanded speed, as a share of the trot's top speed
    float deepestKnee = 0, straightestKnee = 180; // degrees
    std::array<bool, 4> plantedSinceSwap {};
    int sinceSwap = 1000; // ticks

    explicit AutoWalker(WALK_GAIT start,
                        KinematicsVariant variant = socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI)
        : config(*kinConfigFor(variant)) {
        walk.configure(config);
        body.ym = config.default_body_height;
        body.updateFeet(config.default_feet_positions);
        static_cast<MotionState &>(walk).begin();
        start == WALK_GAIT::CRAWL ? walk.set_mode_crawl() : walk.set_mode_trot();
    }

    float speedShare() const {
        WalkState trot;
        trot.set_mode_trot();
        const gait_state_t &steps = walk.steps();
        const float stroke =
            std::max(std::hypot(steps.step_x, steps.step_z) / config.max_step_length, std::fabs(steps.step_angle));
        return stroke * walk.stanceRate(0.5f) / trot.stanceRate(0.5f);
    }

    // Holds the forward stick `ly`, the turn stick `rx` and the sideways stick `lx` for `ticks` ticks.
    void hold(float ly, int ticks, float rx = 0, float lx = 0) { follow({lx, ly, rx, 0, 0.5f, 0.5f, 0.5f}, ticks); }

    void follow(const CommandMsg &command, int ticks) {
        static_cast<MotionState &>(walk).handleCommand(command);
        Kinematics kinematics(config);
        for (int t = 0; t < ticks; t++) {
            const WALK_GAIT before = walk.gait();
            const auto down = walk.stance();
            float feet[4][3];
            for (int leg = 0; leg < 4; leg++)
                for (int axis = 0; axis < 3; axis++) feet[leg][axis] = body.feet[leg][axis];
            static_cast<MotionState &>(walk).step(body, DT);
            const auto downAfter = walk.stance();
            for (int leg = 0; leg < 4; leg++)
                for (int axis = 0; axis < 3; axis++)
                    worstFootStep = std::max(worstFootStep, std::fabs(body.feet[leg][axis] - feet[leg][axis]));
            sinceSwap++;
            if (walk.gait() != before) {
                swaps++;
                sinceSwap = 0;
                plantedSinceSwap.fill(true);
                for (int leg = 0; leg < 4; leg++) swappedWithAFootUp |= !down[leg] || !downAfter[leg];
            }
            for (int leg = 0; leg < 4; leg++) plantedSinceSwap[leg] = plantedSinceSwap[leg] && downAfter[leg];
            const auto apart = [](const auto &at, int a, int b) {
                return std::hypot(at[a][0] - at[b][0], at[a][2] - at[b][2]);
            };
            for (int a = 0; a < 4 && sinceSwap < 10; a++)
                for (int b = 0; b < a; b++)
                    if (plantedSinceSwap[a] && plantedSinceSwap[b])
                        worstSwapSlide =
                            std::max(worstSwapSlide, std::fabs(apart(body.feet, a, b) - apart(feet, a, b)));
            slowest = std::min(slowest, speedShare());
            float angles[12];
            kinematics.calculate_inverse_kinematics(body, angles);
            for (int leg = 0; leg < 4; leg++) {
                const float bend = angles[3 * leg + 2] - (config.kneeFollowsFemur ? angles[3 * leg + 1] : 0);
                deepestKnee = std::max(deepestKnee, bend);
                straightestKnee = std::min(straightestKnee, bend);
            }
        }
    }
};

// A stick that leaves the band of the gait in force mid-walk changes the gait while the body walks on: between two
// steps, with all four feet down, no planted foot slides on the ground, and no knee leaves the walk's bounds. The swap
// used to bring the walk to a standstill, which took the Pico about a second to walk at the new speed.
static void autoSwapsTheGaitWithoutStopping() {
    struct Direction {
        float ly, rx, lx;
    };
    const Direction directions[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.7f, 0, 0.7f}, {0.8f, -0.5f, 0}};
    for (const KinematicsVariant variant : VARIANTS)
        for (const Direction &d : directions)
            for (int delay = 0; delay < 100; delay += 9) { // the stick moves anywhere in either gait's cycle
                AutoWalker walker(WALK_GAIT::TROT, variant);
                walker.walk.set_auto_gait(true);
                const auto hold = [&](float stick, int ticks) {
                    walker.hold(stick * d.ly, ticks, stick * d.rx, stick * d.lx);
                };
                hold(0.15f, 400 + delay);
                CHECK(walker.walk.gait() == WALK_GAIT::CRAWL);
                const int swaps = walker.swaps;
                const float slow = walker.speedShare();
                walker.slowest = INFINITY;
                walker.deepestKnee = walker.worstSwapSlide = 0;
                walker.straightestKnee = 180;
                hold(0.6f, 250 + delay);
                CHECK(walker.walk.gait() == WALK_GAIT::TROT);
                hold(0.15f, 400);
                CHECK(walker.walk.gait() == WALK_GAIT::CRAWL);
                CHECK(walker.swaps == swaps + 2);
                CHECK(!walker.swappedWithAFootUp);
                const bool kept = walker.slowest > 0.95f * slow, smooth = walker.worstSwapSlide < 0.0001f;
                const bool bent = walker.straightestKnee > WalkState::MIN_KNEE_BEND_DEG - 0.5f &&
                                  walker.deepestKnee < WalkState::MAX_KNEE_BEND_DEG + 0.5f;
                if (!kept || !smooth || !bent)
                    std::printf(
                        "%s ly=%.1f rx=%.1f lx=%.1f after %d ticks: slowest %.3f of %.3f, foot slide %.3f mm, "
                        "knees %.1f to %.1f deg\n",
                        variantName(variant), d.ly, d.rx, d.lx, delay, walker.slowest, slow,
                        walker.worstSwapSlide * 1000, walker.straightestKnee, walker.deepestKnee);
                CHECK(kept);
                CHECK(smooth);
                CHECK(bent);
            }
}

// Letting the stick go at any moment about a swap ends the walk with every foot home, eased there, and it walks on
// from that stand as from any other.
static void autoStandsWithItsFeetHomeAfterASwap() {
    AutoWalker trot(WALK_GAIT::TROT), crawl(WALK_GAIT::CRAWL);
    trot.hold(1.0f, 300);
    crawl.hold(1.0f, 600);
    const float baseline = std::max(trot.worstFootStep, crawl.worstFootStep); // either gait's own fastest swing
    for (const bool toTrot : {true, false})
        for (int held = 1; held < 120; held += 3) {
            AutoWalker walker(WALK_GAIT::TROT);
            walker.walk.set_auto_gait(true);
            walker.hold(toTrot ? 0.15f : 0.6f, 300);
            walker.hold(toTrot ? 0.6f : 0.15f, held);
            walker.hold(0, 3000);
            float furthest = 0;
            for (int leg = 0; leg < 4; leg++)
                for (const int axis : {0, 2}) // level; a stop leaves them up to the stance's dip lower
                    furthest = std::max(furthest, std::fabs(walker.body.feet[leg][axis] -
                                                            walker.config.default_feet_positions[leg][axis]));
            walker.hold(toTrot ? 0.15f : 0.6f, 200);
            const bool home = furthest < 0.001f, eased = walker.worstFootStep <= baseline + 1e-4f;
            if (!home || !eased)
                std::printf("let go %d ticks after the stick %s: a foot %.2f mm from home, %.2f mm in a tick of %.2f\n",
                            held, toTrot ? "rose" : "fell", furthest * 1000, walker.worstFootStep * 1000,
                            baseline * 1000);
            CHECK(home);
            CHECK(eased);
        }
}

// A stick let go from the rim passes through the crawl's band on its way to the centre: the trot stops in the trot.
static void autoKeepsTheTrotOnAStickLetGo() {
    for (const int release : {15, 60, 120}) // ticks from the rim to the centre
        for (int delay = 0; delay < 50; delay++) {
            AutoWalker walker(WALK_GAIT::TROT);
            walker.walk.set_auto_gait(true);
            walker.hold(1.0f, 200 + delay);
            for (int tick = release; tick >= 0; tick--) walker.hold(float(tick) / release, 1);
            walker.hold(0, 200);
            CHECK(walker.walk.gait() == WALK_GAIT::TROT);
            CHECK(walker.walk.standsStill());
            CHECK(walker.swaps == 0);
        }
}

// A stick pushed from the centre to the rim passes through the crawl's band on its way; the walk waits for it to
// settle, without moving, and starts in the trot.
static void autoStartsInTheGaitTheSettledStickAsks() {
    AutoWalker walker(WALK_GAIT::CRAWL);
    walker.walk.set_auto_gait(true);
    for (int tick = 1; tick <= 15; tick++) walker.hold(tick / 15.0f, 1);
    CHECK(walker.walk.steps().step_x == 0);
    CHECK(walker.walk.gait() == WALK_GAIT::CRAWL);
    walker.hold(1.0f, 100);
    CHECK(walker.walk.gait() == WALK_GAIT::TROT);
    CHECK(walker.walk.steps().step_x > 0);
    CHECK(walker.swaps == 1);
}

// A stick that wavers about the boundary while walking keeps the gait the walk is in, without a stop.
static void autoDoesNotChatterAtTheBoundary() {
    for (const float start : {0.1f, 0.6f}) {
        AutoWalker walker(WALK_GAIT::TROT);
        walker.walk.set_auto_gait(true);
        walker.hold(start, 300);
        const WALK_GAIT gait = walker.walk.gait();
        const int swaps = walker.swaps;
        float slowest = INFINITY;
        for (int pass = 0; pass < 20; pass++) {
            for (const float stick : {0.17f, 0.215f, 0.19f, 0.22f, 0.175f}) {
                walker.hold(stick, 10);
                if (pass > 0) slowest = std::min(slowest, std::fabs(walker.walk.steps().step_x));
            }
        }
        if (walker.swaps != swaps)
            std::printf("AUTO from stick %.1f swapped %d times on a wavering stick\n", start, walker.swaps - swaps);
        CHECK(walker.swaps == swaps);
        CHECK(walker.walk.gait() == gait);
        // No stop for a swap either: once the stroke had come up from the start, it stayed near the wavering stick's.
        const float stroke = gait == WALK_GAIT::CRAWL ? AUTO_CRAWL_STROKE : 1;
        CHECK(slowest > 0.15f * stroke * walker.config.max_step_length);
    }
}

// Swapping the schedules moves no foot further in a tick than either gait does by itself over the same walk.
static void autoSwapsWithoutAJump() {
    const auto profile = [](AutoWalker &walker) {
        for (const float stick : {0.0f, 0.15f, 0.0f, 0.95f, 0.0f, 0.15f, 0.95f, 0.15f, 0.0f}) walker.hold(stick, 400);
    };
    AutoWalker autoWalker(WALK_GAIT::TROT), trot(WALK_GAIT::TROT), crawl(WALK_GAIT::CRAWL);
    autoWalker.walk.set_auto_gait(true);
    profile(autoWalker);
    profile(trot);
    profile(crawl);
    const float baseline = std::max(trot.worstFootStep, crawl.worstFootStep);
    if (autoWalker.worstFootStep > baseline + 1e-4f)
        std::printf("AUTO moved a foot %.2f mm in a tick, trot %.2f, crawl %.2f\n", autoWalker.worstFootStep * 1000,
                    trot.worstFootStep * 1000, crawl.worstFootStep * 1000);
    CHECK(autoWalker.swaps == 5);
    CHECK(autoWalker.worstFootStep <= baseline + 1e-4f);
}

// The crawl leaves the body over three feet when it stops; the trot's reach bound has no room for that, so AUTO's
// trot centres it before it walks.
static void autoCentresTheBodyTheCrawlShiftedBeforeItTrots() {
    AutoWalker walker(WALK_GAIT::CRAWL);
    walker.walk.set_auto_gait(true);
    walker.hold(0.05f, 300);
    walker.hold(0, 300);
    const float shifted = std::hypot(walker.body.xm, walker.body.zm);
    float shiftAtStart = -1;
    for (int tick = 0; tick < 200; tick++) {
        walker.hold(1.0f, 1);
        if (shiftAtStart < 0 && walker.walk.gait() == WALK_GAIT::TROT && walker.walk.steps().step_x > 0.001f)
            shiftAtStart = std::hypot(walker.body.xm, walker.body.zm);
    }
    CHECK(walker.walk.gait() == WALK_GAIT::TROT);
    if (!(shifted > 0.005f) || !(shiftAtStart >= 0 && shiftAtStart <= WalkState::TROT_CENTRED_M))
        std::printf("crawl shift %.2f mm, at the trot's start %.3f mm\n", shifted * 1000, shiftAtStart * 1000);
    CHECK(shifted > 0.005f);
    CHECK(shiftAtStart >= 0 && shiftAtStart <= WalkState::TROT_CENTRED_M);
    CHECK(std::hypot(walker.body.xm, walker.body.zm) <= 1e-4f);
}

// A step height changed mid-walk reaches a raised foot as eased as the walk's own swing moves it: taken in one tick,
// it moved the foot by the whole change at once.
static void aNewStepHeightEasesARaisedFootUp() {
    const KinConfig &config = *kinConfigFor(socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI);
    WalkState walk;
    walk.configure(config);
    MotionState &state = walk;
    body_state_t body;
    body.ym = config.default_body_height;
    body.updateFeet(config.default_feet_positions);
    state.begin();
    const CommandMsg low {0, 0.5f, 0, 0, 0.5f, 0.5f, 0.2f}, high {0, 0.5f, 0, 0, 0.5f, 0.5f, 1.0f};
    const auto worstLift = [&](int ticks) {
        float worst = 0;
        for (int t = 0; t < ticks; t++) {
            float before[4];
            for (int leg = 0; leg < 4; leg++) before[leg] = body.feet[leg][1];
            state.step(body, DT);
            for (int leg = 0; leg < 4; leg++) worst = std::max(worst, std::fabs(body.feet[leg][1] - before[leg]));
        }
        return worst;
    };
    state.handleCommand(high);
    worstLift(300);
    const float steadyHigh = worstLift(300);
    state.handleCommand(low);
    worstLift(300);

    // On, until a foot is halfway through its swing, at its highest.
    int raised = -1;
    for (int t = 0; t < 200 && raised < 0; t++) {
        state.step(body, DT);
        for (int leg = 0; leg < 4; leg++) {
            const float swing = (std::fmod(walk.phase_time + walk.phase_offset[leg], 1.0f) - walk.stand_offset) /
                                (1 - walk.stand_offset);
            if (swing > 0.45f && swing < 0.55f) raised = leg;
        }
    }
    CHECK(raised >= 0);
    if (raised < 0) return;
    const float before = body.feet[raised][1];
    state.handleCommand(high);
    state.step(body, DT);
    const float jump = std::fabs(body.feet[raised][1] - before);
    if (jump > steadyHigh)
        std::printf("a new step height moved a raised foot %.2f mm in a tick, the walk itself at most %.2f mm\n",
                    jump * 1000, steadyHigh * 1000);
    CHECK(jump <= steadyHigh);
    worstLift(100);
    CHECK(std::fabs(walk.steps().step_height - config.max_step_height) < 0.01f * config.max_step_height);
}

// AUTO asks the body for the stick's share of the trot's top speed, forward and turning, whichever gait walks it: at
// the same stroke the crawl's slower clock and longer stance walked the body about 4.5 times slower than the trot, so
// the speed jumped where AUTO swapped them.
static void autoCommandsOneSpeedPerStickInEitherGait() {
    WalkState trot;
    trot.set_mode_trot();
    const float trotRate = trot.stanceRate(0.5f); // stances per second; a full stick's stroke each is the top speed
    struct Case {
        float stick;
        WALK_GAIT start;
    };
    const Case cases[] = {{0.05f, WALK_GAIT::CRAWL},
                          {0.1f, WALK_GAIT::CRAWL},
                          {AUTO_CRAWL_MAX - 0.005f, WALK_GAIT::CRAWL},
                          {AUTO_CRAWL_MAX + 0.005f, WALK_GAIT::TROT},
                          {0.5f, WALK_GAIT::CRAWL},
                          {1.0f, WALK_GAIT::CRAWL}};
    for (const bool turning : {false, true}) {
        bool crawled = false, trotted = false;
        for (const Case &c : cases) {
            AutoWalker walker(c.start);
            walker.walk.set_auto_gait(true);
            walker.hold(turning ? 0 : c.stick, 300, turning ? c.stick : 0);
            const gait_state_t &steps = walker.walk.steps();
            const float stroke = turning ? steps.step_angle : steps.step_x / walker.config.max_step_length;
            const float share = stroke * walker.walk.stanceRate(0.5f) / trotRate;
            const bool crawling = walker.walk.gait() == WALK_GAIT::CRAWL;
            (crawling ? crawled : trotted) = true;
            if (std::fabs(share - c.stick) > 0.01f * c.stick)
                std::printf("AUTO %s at stick %.3f in the %s: %.3f of the trot's top speed\n",
                            turning ? "turning" : "forward", c.stick, crawling ? "crawl" : "trot", share);
            CHECK(std::fabs(share - c.stick) <= 0.01f * c.stick);
        }
        CHECK(crawled && trotted);
    }
}

// While every foot is down a new step height moves nothing, so a walk takes it at once: eased from the variant's
// default instead, a Yertle's first steps in the app's simulation lifted high enough to topple it.
static void aWalkLiftsItsFirstFootAtTheCommandedStepHeight() {
    const KinematicsVariant variants[] = {socket_message_KinematicsVariant_SPOTMICRO_ESP32,
                                          socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI,
                                          socket_message_KinematicsVariant_SPOTMICRO_YERTLE};
    for (KinematicsVariant variant : variants) {
        const KinConfig &config = *kinConfigFor(variant);
        WalkState walk;
        walk.configure(config);
        MotionState &state = walk;
        body_state_t body;
        body.ym = config.default_body_height;
        body.updateFeet(config.default_feet_positions);
        state.begin();
        state.handleCommand({0, 1, 0, 0, 0.5f, 0.5f, 0.5f});
        const float commanded = 0.5f * config.max_step_height;
        bool lifted = false;
        for (int t = 0; t < 100 && !lifted; t++) {
            state.step(body, DT);
            const auto down = walk.stance();
            lifted = !(down[0] && down[1] && down[2] && down[3]);
        }
        CHECK(lifted);
        if (std::fabs(walk.steps().step_height - commanded) > 1e-6f)
            std::printf("%s lifted its first foot at a step height of %.1f mm, commanded %.1f mm\n",
                        variantName(variant), walk.steps().step_height * 1000, commanded * 1000);
        CHECK(std::fabs(walk.steps().step_height - commanded) <= 1e-6f);
    }
}

// The stop a walk predicts is the one it takes: centring the sticks anywhere in the cycle, the odometry of the feet it
// walks until it stands still lands where stopStep said, walking, strafing and turning, slow and at a full stick.
// Within 3 mm and 1.5 degrees, measured up to 2.4 mm and 1.1 at a full stick: the odometry counts a foot from the
// second sample it is down at, and the prediction samples the stop every 20 ms where the walk ticks every 10 ms, slowed
// at a full stick by the joints' speed cap.
static void theStopAWalkPredictsIsTheOneItTakes() {
    const KinConfig &config = KIN_CONFIG_SPOTMICRO_ESP32_MINI;
    const float sticks[][3] = {{0, 1, 0}, {0, 0.3f, 0}, {-0.6f, 0, 0}, {0, 0, 1}, {0, 0, -0.3f}, {0.5f, 0.5f, 0.3f}};
    float worstPosition = 0, worstTurn = 0, longest = 0;
    for (const auto &stick : sticks) {
        for (int stopAt = 0; stopAt < 20; stopAt++) {
            WalkState walk;
            walk.configure(config);
            MotionState &state = walk;
            body_state_t body;
            body.ym = config.default_body_height;
            body.updateFeet(config.default_feet_positions);
            state.begin();
            state.handleCommand({stick[0], stick[1], stick[2], 0, 0.5f, 0.5f, 0.5f});
            for (int i = 0; i < 100 + 3 * stopAt; i++) state.step(body, DT);
            const BodyStep predicted = walk.stopStep(body);
            KinematicOdometry odometry;
            odometry.update(body, walk.stance());
            state.handleCommand({0, 0, 0, 0, 0.5f, 0.5f, 0.5f});
            int ticks = 0;
            for (; !walk.standsStill() && ticks < 300; ticks++) {
                state.step(body, DT);
                odometry.update(body, walk.stance());
            }
            CHECK(walk.standsStill());
            const OdometryEstimate &stopped = odometry.estimate();
            worstPosition =
                std::max(worstPosition, std::hypot(stopped.x - predicted.forward, stopped.y - predicted.left));
            worstTurn = std::max(worstTurn, std::fabs(stopped.yaw - predicted.turn));
            longest = std::max(longest, ticks * DT);
        }
    }
    std::printf("stop predictions: worst %.2f mm, %.3f degrees; the longest stop %.2f s\n", worstPosition * 1000,
                worstTurn * 180 / static_cast<float>(M_PI), longest);
    CHECK(worstPosition < 0.003f);
    CHECK(worstTurn < 1.5f * static_cast<float>(M_PI) / 180);
    CHECK(longest < WalkState::STOP_PREDICTION_DT_S * WalkState::STOP_PREDICTION_STEPS);
}

// A WalkState asked to climb, and what its feet, knees and body do.
struct Climber : AutoWalker {
    static constexpr float NO_SLIDER = 0.1f; // the climb walks its own posture and pace, whatever the sliders say

    explicit Climber(KinematicsVariant variant, WALK_GAIT start = WALK_GAIT::TROT) : AutoWalker(start, variant) {}

    void climb(float ly, int ticks, float rx = 0, float lx = 0, bool on = true) {
        CommandMsg command {lx, ly, rx, 0, NO_SLIDER, NO_SLIDER, NO_SLIDER};
        command.climb = on;
        follow(command, ticks);
    }
};

// A climbing foot rises beside the step, passes over it and comes down on it: below most of its lift it stays where it
// lifted or lands. The walk's own swing goes forward as it rises, into the riser.
static void aClimbingFootGoesUpThenOverThenDown() {
    for (const KinematicsVariant variant : VARIANTS) {
        Climber climber(variant);
        climber.climb(1, 600);
        const KinConfig &config = climber.config;
        // The climb asks the whole step height; at its body height the knees fold far enough for most of it.
        const float leastLift = 0.7f * config.max_step_height;
        float highest[4] = {}, lowest = INFINITY, furthestOffEnd = 0;
        for (int tick = 0; tick < 800; tick++) {
            climber.climb(1, 1);
            const auto down = climber.walk.stance();
            for (int leg = 0; leg < 4; leg++) {
                const float lift = climber.body.feet[leg][1] - config.default_feet_positions[leg][1];
                const float along = climber.body.feet[leg][0] - config.default_feet_positions[leg][0];
                highest[leg] = std::max(highest[leg], lift);
                const float half = 0.5f * climber.walk.strokeShare() * climber.walk.steps().step_x;
                if (!down[leg] && lift > 0 && lift < 0.9f * climber.walk.swing_height)
                    furthestOffEnd = std::max(furthestOffEnd, half - std::fabs(along));
            }
        }
        for (const float lift : highest) lowest = std::min(lowest, lift);
        if (!(lowest > leastLift) || !(furthestOffEnd < 0.05f * config.max_step_length))
            std::printf("%s climbs with a lift of %.1f mm of %.1f, off its ends by %.1f mm while low\n",
                        variantName(variant), lowest * 1000, config.max_step_height * 1000, furthestOffEnd * 1000);
        CHECK(lowest > leastLift);
        CHECK(furthestOffEnd < 0.05f * config.max_step_length);
    }
}

// Whichever way it climbs, no knee leaves the walk's bounds and no foot jumps.
static void aClimbStaysWithinReachInEveryDirection() {
    const float directions[][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {0.7f, 0, 0.7f}, {0.8f, -0.5f, 0}};
    for (const KinematicsVariant variant : VARIANTS)
        for (const auto &[ly, rx, lx] : directions) {
            Climber climber(variant);
            climber.climb(ly, 200, rx, lx);
            climber.deepestKnee = 0;
            climber.straightestKnee = 180;
            climber.climb(ly, 1000, rx, lx);
            const bool bent = climber.straightestKnee > WalkState::MIN_KNEE_BEND_DEG - 0.5f &&
                              climber.deepestKnee < WalkState::MAX_KNEE_BEND_DEG + 0.5f;
            if (!bent)
                std::printf("%s climbs ly=%.1f rx=%.1f lx=%.1f with knees %.1f to %.1f deg\n", variantName(variant), ly,
                            rx, lx, climber.straightestKnee, climber.deepestKnee);
            CHECK(bent);
            CHECK(climber.walk.steps().step_x != 0 || climber.walk.steps().step_z != 0 ||
                  climber.walk.steps().step_angle != 0);
        }
}

// The body leans ahead as it climbs, so the feet already up carry it. It climbs forward only: backing off, leaning
// would tip it.
static void aClimbLeansAheadGoingForward() {
    const auto lean = [](float ly, float rx) {
        Climber climber(socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI);
        climber.climb(ly, 800, rx);
        float sum = 0;
        for (int tick = 0; tick < 800; tick++) {
            climber.climb(ly, 1, rx);
            sum += climber.body.xm;
        }
        return sum / 800;
    };
    CHECK(lean(1, 0) > 0.015f);
    CHECK(std::fabs(lean(-1, 0)) < 0.003f);
    CHECK(std::fabs(lean(0, 1)) < 0.003f);
}

// Asked to climb mid-walk, the walk stops on all four feet, climbs, and once let go walks on in its gait, or in the one
// chosen meanwhile.
static void aClimbIsTakenAndLeftAtAStandstill() {
    Climber steady(socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI);
    steady.climb(1, 600);
    steady.worstFootStep = 0;
    steady.climb(1, 800);
    for (const bool chosenMeanwhile : {false, true}) {
        Climber climber(socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI);
        climber.climb(1, 300, 0, 0, false);
        CHECK(climber.walk.gait() == WALK_GAIT::TROT);
        climber.worstFootStep = 0;
        climber.climb(1, 400);
        CHECK(climber.walk.climbs());
        CHECK(climber.walk.gait() == WALK_GAIT::CRAWL);
        CHECK(climber.walk.steps().step_x > 0.9f * climber.config.max_step_length);
        if (chosenMeanwhile) climber.walk.select_gait(WALK_GAIT::CRAWL);
        CHECK(climber.walk.climbs());
        climber.climb(1, 400, 0, 0, false);
        CHECK(!climber.walk.climbs());
        CHECK(climber.walk.gait() == (chosenMeanwhile ? WALK_GAIT::CRAWL : WALK_GAIT::TROT));
        CHECK(!climber.swappedWithAFootUp);
        CHECK(climber.worstFootStep <= 1.1f * steady.worstFootStep); // the ticks fall elsewhere in its swings
    }
}

// AUTO neither picks the climb's gait nor its stroke.
static void autoClimbsAsAnyGaitDoes() {
    Climber climber(socket_message_KinematicsVariant_SPOTMICRO_ESP32_MINI);
    climber.walk.set_auto_gait(true);
    climber.climb(0.5f, 500);
    CHECK(climber.walk.climbs());
    CHECK(climber.walk.gait() == WALK_GAIT::CRAWL);
    CHECK(climber.swaps == 0); // it took the climb with the command, before its first tick
    CHECK(std::fabs(climber.walk.steps().step_x - 0.5f * climber.config.max_step_length) < 0.001f);
    climber.climb(0.5f, 500, 0, 0, false);
    CHECK(!climber.walk.climbs());
    CHECK(climber.walk.gait() == WALK_GAIT::TROT);
}

int main() {
    theStopAWalkPredictsIsTheOneItTakes();
    aStanceFootStaysDownAndLiftsOffLevelInEveryDirection();
    aWalkLiftsItsFirstFootAtTheCommandedStepHeight();
    autoCommandsOneSpeedPerStickInEitherGait();
    aNewStepHeightEasesARaisedFootUp();
    autoPicksTheGaitBySpeedWithHysteresis();
    autoSwapsTheGaitWithoutStopping();
    autoKeepsTheTrotOnAStickLetGo();
    autoStandsWithItsFeetHomeAfterASwap();
    aClimbingFootGoesUpThenOverThenDown();
    aClimbStaysWithinReachInEveryDirection();
    aClimbLeansAheadGoingForward();
    aClimbIsTakenAndLeftAtAStandstill();
    autoClimbsAsAnyGaitDoes();
    autoStartsInTheGaitTheSettledStickAsks();
    autoDoesNotChatterAtTheBoundary();
    autoSwapsWithoutAJump();
    autoCentresTheBodyTheCrawlShiftedBeforeItTrots();
    std::printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
