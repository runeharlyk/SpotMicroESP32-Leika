import {
    AnimationStatus,
    ControllerData,
    KinematicsVariant,
    ModesEnum,
    WalkGaits,
    type AnimationParam
} from '$lib/platform_shared/message'
import { Animation } from '$lib/platform_shared/animation'
import type { Variant } from './kin-config'
import type { BodyState } from './kinematics'
import type { MotionModule } from './motion_wasm.mjs'

/** The IMU as the firmware reads it: REP-103 angles in radians, and the gyro's rates in rad/s since the last tick. */
export interface ImuReading {
    roll: number
    pitch: number
    gyro: [x: number, y: number, z: number]
}

export const LEVEL: ImuReading = { roll: 0, pitch: 0, gyro: [0, 0, 0] }

// The places of MotionSnapshot's four-byte fields (esp32/test/host/motion_api.cpp).
const FIELD = {
    angles: 0,
    mode: 12,
    walkedGait: 14,
    clipState: 21,
    clipTime: 22,
    clipClamped: 23,
    body: 24,
    feet: 30
} as const
const FIELDS = 42

let loading: Promise<MotionModule> | undefined

/** The firmware's motion code, loaded once per page; a failed load is tried again. */
export const loadMotion = () =>
    (loading ??= import('./motion_wasm.mjs')
        .then(({ default: create }) => create())
        .catch(error => {
            loading = undefined
            throw error
        }))

/**
 * The firmware's MotionService (esp32/src/motion.cpp) for one kinematics variant: mode, gait, controller input and
 * clips in, servo-convention joint angles (degrees) out, one call per control tick. What is asked for holds at once,
 * and moves the legs from the next tick on.
 */
export class FirmwareMotion {
    private readonly robot: number
    private input = ControllerData.create()
    private driven = false
    private imu = LEVEL
    private clip = ''
    private floats = new Float32Array(FIELDS)
    private integers = new Int32Array(FIELDS)

    constructor(
        private readonly wasm: MotionModule,
        variant: Variant
    ) {
        this.robot = wasm._motion_new(KinematicsVariant[variant])
        this.tick(0)
    }

    /** Gives its memory back; nothing may be called after. */
    dispose() {
        this.wasm._motion_free(this.robot)
    }

    /** The mode the robot is in: ANIMATE while a clip plays, which no request selects. */
    get mode(): ModesEnum {
        return this.integers[FIELD.mode]
    }

    /** The schedule the legs walk, TROT or CRAWL, also when AUTO picked it. */
    walkedGait(): WalkGaits {
        return this.integers[FIELD.walkedGait]
    }

    /** The body pose and foot targets the legs were last sent to. */
    get body(): BodyState {
        const [omega, phi, psi, xm, ym, zm] = this.floats.subarray(FIELD.body)
        const feet = [0, 1, 2, 3].map(foot => [
            ...this.floats.subarray(FIELD.feet + 3 * foot, FIELD.feet + 3 * foot + 3)
        ])
        return { omega, phi, psi, xm, ym, zm, feet }
    }

    setMode(mode: ModesEnum) {
        this.wasm._motion_set_mode(this.robot, mode)
        this.tick(0)
    }

    setGait(gait: WalkGaits) {
        this.wasm._motion_set_gait(this.robot, gait)
        this.tick(0)
    }

    /** How fast the servos turn a joint (deg/s), which caps the walk. */
    useServoSpeedLimit(limit: number) {
        this.wasm._motion_servo_speed(this.robot, limit)
    }

    /** Held until the next input: every tick sends it again, as the app does before the robot's dead-man stop. */
    handleInput(input: ControllerData) {
        this.input = ControllerData.fromPartial(input)
        this.driven = true
    }

    /** Plays `clip` from the live legs; false when the robot refuses it, as it does while the legs are unpowered. */
    playClip(clip: Animation, params: AnimationParam[]): boolean {
        if (this.mode === ModesEnum.DEACTIVATED) return false
        const { wasm } = this
        const bytes = Animation.encode(clip).finish()
        const count = params.length
        const at = wasm._malloc(8 * count + bytes.length)
        const values = at + 4 * count
        const encoded = values + 4 * count
        params.forEach(({ id, value }, i) => {
            wasm.HEAP32[at / 4 + i] = id
            wasm.HEAPF32[values / 4 + i] = value
        })
        wasm.HEAPU8.set(bytes, encoded)
        const refused = wasm._motion_play(this.robot, encoded, bytes.length, at, values, count)
        wasm._free(at)
        if (refused) return false
        this.clip = clip.name
        this.tick(0)
        return true
    }

    stopClip() {
        this.wasm._motion_stop_clip(this.robot)
        this.tick(0)
    }

    /** The status the robot broadcasts. */
    animationStatus(): AnimationStatus {
        return AnimationStatus.create({
            name: this.clip,
            state: this.integers[FIELD.clipState],
            t: this.floats[FIELD.clipTime],
            clampedMask: this.integers[FIELD.clipClamped]
        })
    }

    /** The joint angles last sent: legs front-left, front-right, rear-left, rear-right, each coxa, femur, tibia. */
    angles(): number[] {
        return [...this.floats.subarray(FIELD.angles, FIELD.angles + 12)]
    }

    /** One control tick `dt` seconds after the last. */
    update(dt: number, imu: ImuReading): number[] {
        this.imu = imu
        this.tick(dt)
        return this.angles()
    }

    // A tick of 0 s takes what was asked for and moves nothing.
    private tick(dt: number) {
        const { wasm, robot, input, imu } = this
        if (this.driven)
            wasm._motion_input(
                robot,
                input.left?.x ?? 0,
                input.left?.y ?? 0,
                input.right?.x ?? 0,
                input.right?.y ?? 0,
                input.height,
                input.speed,
                input.s1,
                Number(input.holdHeading),
                Number(input.climb)
            )
        const at = wasm._motion_tick(robot, dt, imu.roll, imu.pitch, ...imu.gyro) / 4
        this.floats = wasm.HEAPF32.slice(at, at + FIELDS)
        this.integers = wasm.HEAP32.slice(at, at + FIELDS)
    }
}
