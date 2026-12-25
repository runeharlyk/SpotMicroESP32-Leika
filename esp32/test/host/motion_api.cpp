// The firmware's motion code behind a C interface, for the simulated robots: the Python simulation loads it as a native
// library (simulation/src/robot/firmware_motion.py) and the web app as WebAssembly (app/scripts/build_motion.js). Each
// handle is one robot with a clock of its own, stepped by its caller; every other call takes effect on the next step,
// as a message to the robot does.
//
// The stubbed esp_timer is one clock for the program, so calls must not overlap, for different robots either.
#include <cmath>
#include <cstring>
#include <memory>
#include <pb_decode.h>
#include <animation/animation_codec.h>
#include <motion.h>
#include <variant.h>

#ifdef _WIN32
#define EXPORTED extern "C" __declspec(dllexport)
#else
#define EXPORTED extern "C" __attribute__((visibility("default"), used))
#endif

/** What a step left the robot in. Every field is four bytes, so a reader finds each by its place. */
struct MotionSnapshot {
    float angles[12]; // deg, servo space, legs fl, fr, rl, rr
    int32_t mode, gait, walkedGait;
    float lx, ly, rx; // the sticks in force
    int32_t goalState;
    float goalProgress, goalTimeout;
    int32_t clipState;
    float clipTime;
    uint32_t clipClamped;
    float omega, phi, psi, xm, ym, zm; // the body, deg and m, and its feet, as kinematics.h has them
    float feet[4][3];
};

/** Dead reckoning since the last reset or deactivation: metres and radians. */
struct MotionOdometry {
    float x, y, yaw, distance, kinematicYaw;
};

struct Robot {
    MotionService motion;
    int64_t nowUs = 0;
    float gyroYaw = 0;
    MotionSnapshot snapshot {};
    MotionOdometry odometry {};
};

/** A deactivated robot of this KinematicsVariant, or null for a variant the firmware does not drive. */
EXPORTED Robot *motion_new(int variant) {
    const auto known = static_cast<KinematicsVariant>(variant);
    if (!knownVariant(known)) return nullptr;
    fake_timer::nowUs = 1000000; // past 0, which the firmware reads as "no input yet"
    auto *robot = new Robot;
    robot->nowUs = fake_timer::nowUs;
    robot->motion.useConfig(kinConfigFor(known));
    robot->motion.begin();
    return robot;
}

EXPORTED void motion_free(Robot *robot) { delete robot; }

EXPORTED void motion_set_mode(Robot *robot, int mode) {
    robot->motion.inbox.postMode(static_cast<socket_message_ModesEnum>(mode));
}

EXPORTED void motion_set_gait(Robot *robot, int gait) {
    robot->motion.inbox.postGait(static_cast<socket_message_WalkGaits>(gait));
}

/** A ControllerData message; a stick off centre must be sent again within MotionInbox::LINK_TIMEOUT_MS. */
EXPORTED void motion_input(Robot *robot, float lx, float ly, float rx, float ry, float height, float speed, float s1,
                           int holdHeading, int climb) {
    socket_message_ControllerData data = socket_message_ControllerData_init_zero;
    data.has_left = data.has_right = true;
    data.left = {lx, ly};
    data.right = {rx, ry};
    data.height = height;
    data.speed = speed;
    data.s1 = s1;
    data.hold_heading = holdHeading;
    data.climb = climb;
    robot->motion.inbox.postInput(data, robot->nowUs / 1000, robot->nowUs);
}

/** How fast the servos turn a joint (deg/s), which caps the walk. */
EXPORTED void motion_servo_speed(Robot *robot, float limit) { robot->motion.useServoSpeedLimit(limit); }

/** Plays an encoded animation.proto Animation with `count` parameters; why it was refused, or null. */
EXPORTED const char *motion_play(Robot *robot, const uint8_t *bytes, size_t size, const int32_t *ids,
                                 const float *values, int count) {
    auto message = std::make_unique<animation_Animation>();
    *message = animation_Animation_init_zero;
    pb_istream_t stream = pb_istream_from_buffer(bytes, size);
    if (!pb_decode(&stream, animation_Animation_fields, message.get())) return "not a clip";
    auto clip = std::make_shared<anim::Clip>();
    anim::fromProto(*message, *clip);
    if (const char *error = anim::validate(*clip)) return error;
    MotionInbox::Play play {std::move(clip), {}, 0};
    for (int i = 0; i < count && i < anim::PARAM_MAX; i++) play.params[play.paramCount++] = {ids[i], values[i]};
    robot->motion.inbox.postPlay(play);
    return nullptr;
}

EXPORTED void motion_stop_clip(Robot *robot) { robot->motion.inbox.postStopAnimation(); }

/** One target, metres forward or to the left or radians counter-clockwise; 0 when the robot would refuse it. */
EXPORTED int motion_goal(Robot *robot, float forward, float sideways, float turn, float speed) {
    const Goal goal {forward, sideways, turn, speed};
    if (!GoalController::valid(goal)) return 0;
    robot->motion.inbox.postGoal(goal);
    return 1;
}

EXPORTED void motion_cancel_goal(Robot *robot) { robot->motion.inbox.postGoalCancel(); }

EXPORTED const MotionOdometry *motion_odometry(Robot *robot) {
    const FusedEstimate at = robot->motion.odometry();
    robot->odometry = {at.x, at.y, at.yaw, at.distance, at.kinematicYaw};
    return &robot->odometry;
}

EXPORTED void motion_reset_odometry(Robot *robot) { robot->motion.resetOdometry(); }

/**
 * One control tick `dt` seconds after the last, with the IMU's REP-103 roll and pitch (rad) and the gyro's rates
 * (rad/s) over the time since. A tick of 0 s only takes what was sent.
 */
EXPORTED const MotionSnapshot *motion_tick(Robot *robot, float dt, float roll, float pitch, float gyroX, float gyroY,
                                           float gyroZ) {
    robot->nowUs += std::llround(dt * 1e6);
    fake_timer::nowUs = robot->nowUs;
    robot->gyroYaw = std::remainder(robot->gyroYaw + gyroZ * dt, 2.0f * static_cast<float>(M_PI));

    ImuSample imu;
    imu.t_us = robot->nowUs;
    imu.gyro = {gyroX, gyroY, gyroZ};
    imu.gyroYaw = robot->gyroYaw;
    imu.rpy = {roll, pitch, 0};
    imu.gravity = {std::sin(pitch), -std::cos(pitch) * std::sin(roll), -std::cos(pitch) * std::cos(roll)};
    imu.valid = ImuValid::GYRO | ImuValid::ORIENTATION;

    MotionService &motion = robot->motion;
    motion.update(imu, eGestureNone);

    MotionSnapshot &now = robot->snapshot;
    std::copy(motion.getAngles(), motion.getAngles() + 12, now.angles);
    now.mode = motion.mode();
    now.gait = motion.gait();
    now.walkedGait = motion.walkedGait();
    now.lx = motion.currentCommand().lx;
    now.ly = motion.currentCommand().ly;
    now.rx = motion.currentCommand().rx;
    const MotionService::GoalStatus goal = motion.goalStatus();
    now.goalState = static_cast<int32_t>(goal.state);
    now.goalProgress = goal.progress;
    now.goalTimeout = goal.timeout;
    const MotionService::AnimationStatus clip = motion.animationStatus();
    now.clipState = static_cast<int32_t>(clip.state);
    now.clipTime = clip.t;
    now.clipClamped = clip.clampedMask;
    const body_state_t &body = motion.bodyState();
    now.omega = body.omega;
    now.phi = body.phi;
    now.psi = body.psi;
    now.xm = body.xm;
    now.ym = body.ym;
    now.zm = body.zm;
    for (int foot = 0; foot < 4; foot++) std::copy(body.feet[foot], body.feet[foot] + 3, now.feet[foot]);
    return &now;
}
