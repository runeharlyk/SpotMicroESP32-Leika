import { beforeAll, describe, it, expect } from 'vitest'
import esp32 from '../fixtures/firmware-trace-SPOTMICRO_ESP32.json'
import mini from '../fixtures/firmware-trace-SPOTMICRO_ESP32_MINI.json'
import yertle from '../fixtures/firmware-trace-SPOTMICRO_YERTLE.json'
import { FirmwareMotion, LEVEL, loadMotion } from '../../src/lib/simulation/firmware/motion'
import type { MotionModule } from '../../src/lib/simulation/firmware/motion_wasm.mjs'
import { DIR, inverseKinematics } from '../../src/lib/simulation/firmware/kinematics'
import { kinConfig, type Variant } from '../../src/lib/simulation/firmware/kin-config'
import { ControllerData, ModesEnum } from '../../src/lib/platform_shared/message'

// The traces come from the firmware's own headers compiled on the host
// (esp32/test/host/export_firmware_traces.py); regenerate them when the motion code changes.
// The firmware computes in float and the app's kinematics in double; the acos amplifies float
// rounding near a straight leg to about 0.006 degrees on the MINI. A foot carried across AUTO's change of gait is
// moved on from its last position every tick, so the two builds' roundings add up to under 3 micrometres there.
const ANGLE_TOLERANCE = 1e-2
const POSITION_TOLERANCE = 5e-6
const ROTATION_TOLERANCE = 1e-5
// MotionService::update_angles re-sends an angle only once it moved by this, in degrees.
const ANGLE_EPSILON = 0.1
// The trace starts at the default height and sinks to rest, where the robot has lain a while; by this tick, 0.6 s after
// both were told to stand, nothing is left of the difference.
const HEIGHTS_MET = 110

type Trace = typeof esp32
type Tick = Trace['ticks'][number]

const controllerData = ({ lx, ly, rx, ry, h, s, s1 }: Tick['cmd']) =>
    ControllerData.create({
        left: { x: lx, y: ly },
        right: { x: rx, y: ry },
        height: h,
        speed: s,
        s1
    })

const sameCommand = (a: Tick['cmd'], b: Tick['cmd']) =>
    (Object.keys(a) as (keyof Tick['cmd'])[]).every(key => a[key] === b[key])

const worst = (actual: number[], expected: number[]) =>
    Math.max(...actual.map((value, i) => Math.abs(value - expected[i])))

let wasm: MotionModule
beforeAll(async () => {
    wasm = await loadMotion()
})

describe.each([esp32, mini, yertle] as Trace[])('firmware motion ($variant)', trace => {
    const variant = trace.variant as Variant

    it('uses the firmware dimensions of this variant', () => {
        const cfg = kinConfig(variant)
        for (const [key, value] of Object.entries(trace.kin)) {
            expect(cfg[key as keyof typeof trace.kin], key).toBeCloseTo(value, 6)
        }
    })

    it('solves the leg angles of every body the firmware poses', () => {
        const cfg = kinConfig(variant)
        for (const { step, body, ik } of trace.ticks)
            expect(worst(inverseKinematics(cfg, body), ik), `step ${step}`).toBeLessThan(
                ANGLE_TOLERANCE
            )
    })

    it('walks and stands as the robot does', () => {
        const motion = new FirmwareMotion(wasm, variant)
        motion.setMode(ModesEnum.REST)
        for (let tick = 0; tick < 300; tick++) motion.update(trace.dt, LEVEL)
        let previous: Tick | undefined
        for (const tick of trace.ticks) {
            // Messages arrive in the order the trace program replays them: mode, gait, input.
            if (tick.mode !== previous?.mode) motion.setMode(tick.mode)
            if (previous && tick.gait !== previous.gait) motion.setGait(tick.gait)
            if (!previous || !sameCommand(tick.cmd, previous.cmd))
                motion.handleInput(controllerData(tick.cmd))
            previous = tick

            const [roll, pitch] = tick.imu
            const angles = motion.update(trace.dt, { ...LEVEL, roll, pitch })
            const where = `step ${tick.step} (mode ${tick.mode}, gait ${tick.gait})`
            expect(motion.walkedGait(), `${where} walked`).toBe(tick.walked)
            const { feet, omega, phi, psi, xm, ym, zm } = motion.body
            expect(worst(feet.flat(), tick.body.feet.flat()), `${where} feet`).toBeLessThan(
                POSITION_TOLERANCE
            )
            expect(
                worst([omega, phi, psi], [tick.body.omega, tick.body.phi, tick.body.psi]),
                `${where} rotation`
            ).toBeLessThan(ROTATION_TOLERANCE)
            expect(worst([xm, zm], [tick.body.xm, tick.body.zm]), `${where} shift`).toBeLessThan(
                POSITION_TOLERANCE
            )
            if (tick.step < HEIGHTS_MET) continue
            expect(Math.abs(ym - tick.body.ym), `${where} height`).toBeLessThan(POSITION_TOLERANCE)
            expect(
                worst(
                    angles,
                    tick.ik.map((angle, i) => angle * DIR[i])
                ),
                `${where} angles`
            ).toBeLessThan(ANGLE_EPSILON + ANGLE_TOLERANCE)
        }
        motion.dispose()
    })
})

// MotionService::setState: a client that sends its sticks only once the robot reports the mode (the Python client
// does) saw the body leave for the new state's own height until they came, 14 degrees at a joint within 0.3 s.
describe('firmware motion, a mode taking over', () => {
    it('keeps the height and the sticks the controller last sent', () => {
        const motion = new FirmwareMotion(wasm, 'SPOTMICRO_ESP32_MINI')
        const drift = (ticks: number, from: number[]) =>
            Math.max(
                ...Array.from({ length: ticks }, () => worst(motion.update(0.01, LEVEL), from))
            )
        motion.setMode(ModesEnum.STAND)
        motion.handleInput(
            ControllerData.create({ left: {}, right: {}, height: 0.7, speed: 0.5, s1: 0.5 })
        )
        for (let i = 0; i < 100; i++) motion.update(0.01, LEVEL)
        const standing = motion.update(0.01, LEVEL)

        motion.setMode(ModesEnum.WALK)
        expect(drift(30, standing)).toBeLessThanOrEqual(ANGLE_EPSILON)
        motion.setMode(ModesEnum.STAND)
        expect(drift(60, standing)).toBeLessThanOrEqual(ANGLE_EPSILON)
    })
})
