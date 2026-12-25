import { ModesEnum } from '$lib/platform_shared/message'
import type { Variant } from '$lib/kinematics-variants'
import { FirmwareMotion, type ImuReading } from './firmware/motion'
import type { MotionModule } from './firmware/motion_wasm.mjs'
import { DEG2RAD_F } from './firmware/kinematics'
import { JOINT_NAMES, PicoController } from './pico-gait'
import { simulationSticks } from './controls'
import type { ClipPlayer, SimController, SimControls } from './robot-sim'
import { CONTROL_DT } from './timing'

const named = (joints: string[], values: number[]) =>
    Object.fromEntries(joints.map((joint, i) => [joint, values[i]]))

/** The Python simulation's controller (pico-gait.ts); in every mode but Walk it holds the stand pose. */
export class TrainingController implements SimController {
    private controller = new PicoController()

    reset() {
        this.controller = new PicoController()
        return named(JOINT_NAMES, new PicoController().tick([0, 0, 0]))
    }

    tick({ input, mode }: SimControls) {
        return named(JOINT_NAMES, this.controller.tick(simulationSticks(input, mode)))
    }
}

/**
 * How the firmware's 12 servo angles (degrees, MotionService's order: legs front-left, front-right,
 * rear-left, rear-right, each coxa, femur, tibia) land on a model's joints.
 */
export interface JointMap {
    joints: string[]
    sign: number[]
    offset: number[]
    /**
     * Yertle's firmware reports each knee as the shin's angle to the body (theta3 + theta2 in
     * kinematics.h), while its model's knee joint is relative to the thigh: knee minus femur.
     */
    kneeRelativeToBody?: boolean
}

/**
 * The firmware's motion code (firmware/motion.ts). Mode and gait reach it only when they change, as the app's messages
 * reach the robot, so one the robot left on its own, by falling, is not asked for again. It holds its last angles while
 * deactivated.
 */
export class FirmwareController implements SimController {
    private motion: FirmwareMotion
    private previous: { mode: SimControls['mode']; gait: SimControls['gait'] } | undefined
    readonly clips: ClipPlayer = {
        playClip: (clip, params) => this.motion.playClip(clip, params),
        stopClip: () => this.motion.stopClip(),
        animationStatus: () => this.motion.animationStatus()
    }

    constructor(
        private readonly wasm: MotionModule,
        private readonly variant: Variant,
        private readonly map: JointMap
    ) {
        this.motion = new FirmwareMotion(wasm, variant)
    }

    reset() {
        this.motion.dispose()
        this.motion = new FirmwareMotion(this.wasm, this.variant)
        this.previous = undefined
        // Lying in the rest pose, from which the firmware raises a robot that takes up its legs.
        this.motion.setMode(ModesEnum.REST)
        return jointTargets(this.map, this.motion.angles())
    }

    tick({ input, mode, gait }: SimControls, imu: ImuReading) {
        if (mode !== this.previous?.mode) this.motion.setMode(mode)
        if (gait !== this.previous?.gait) this.motion.setGait(gait)
        this.previous = { mode, gait }
        this.motion.handleInput(input)
        return jointTargets(this.map, this.motion.update(CONTROL_DT, imu))
    }

    dispose() {
        this.motion.dispose()
    }
}

/** The model's joint values (rad, by joint name) for the firmware's 12 servo angles (deg, after DIR). */
export function jointTargets(map: JointMap, servoDegrees: number[]) {
    const { joints, sign, offset, kneeRelativeToBody } = map
    const degrees =
        kneeRelativeToBody ?
            servoDegrees.map((angle, i) => (i % 3 === 2 ? angle - servoDegrees[i - 1] : angle))
        :   servoDegrees
    return named(
        joints,
        degrees.map((angle, i) => angle * DEG2RAD_F * sign[i] + offset[i])
    )
}
