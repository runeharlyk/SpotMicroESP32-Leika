import { describe, expect, it } from 'vitest'
import { GaitSettings } from '../../src/lib/platform_shared/api'
import { ControllerData, ModesEnum, WalkGaits } from '../../src/lib/platform_shared/message'
import { FirmwareController, jointTargets } from '../../src/lib/simulation/controllers'
import { FirmwareMotion } from '../../src/lib/simulation/firmware/motion'
import { JOINT_MAPS } from '../../src/lib/simulation/robots'
import { CONTROL_DT } from '../../src/lib/simulation/timing'

const VARIANT = 'SPOTMICRO_ESP32'
const STAND_TICKS = 100
const WALK_TICKS = 300
const input = (ly: number) =>
    ControllerData.create({ left: { x: 0, y: ly }, right: {}, height: 0.5, speed: 0.5, s1: 0.5 })
const SHORT_QUICK_TROT = GaitSettings.create({
    trot: { stride: 0.5, standRatio: 0.6, cadence: 3 }
})

/** The simulated robot's joint targets, stood and then walked forward, with the settings it is given at each tick. */
const simulated = (settingsAt: (tick: number) => GaitSettings | undefined) => {
    const controller = new FirmwareController(VARIANT, JOINT_MAPS[VARIANT])
    controller.reset()
    const stand = {
        input: input(0),
        mode: ModesEnum.STAND,
        gait: WalkGaits.TROT,
        imu: [0, 0] as [number, number]
    }
    for (let tick = 0; tick < STAND_TICKS; tick++) controller.tick(stand)
    return Array.from({ length: WALK_TICKS }, (_, tick) =>
        controller.tick({
            ...stand,
            input: input(1),
            mode: ModesEnum.WALK,
            gaitSettings: settingsAt(tick)
        })
    )
}

/** The firmware port walked the same way, its trot tuned as MotionService tunes it from the stored settings. */
const tunedPort = (tuneAt: number) => {
    const motion = new FirmwareMotion(VARIANT)
    motion.setMode(ModesEnum.STAND)
    motion.setGait(WalkGaits.TROT)
    motion.handleInput(input(0))
    for (let tick = 0; tick < STAND_TICKS; tick++) motion.update(CONTROL_DT, [0, 0])
    motion.setMode(ModesEnum.WALK)
    motion.handleInput(input(1))
    return Array.from({ length: WALK_TICKS }, (_, tick) => {
        if (tick === tuneAt)
            motion.useGaitTuning(
                { stride: 0.5, standRatio: 0.6, cadence: 3 },
                { stride: 0, standRatio: 0, cadence: 0 }
            )
        return jointTargets(JOINT_MAPS[VARIANT], motion.update(CONTROL_DT, [0, 0]))
    })
}

// The app's simulation walks as a robot with these settings stored walks: the gait the settings leave out at its
// defaults, and a change taken on the next tick, mid-walk too.
describe('the simulation with gait settings', () => {
    it('walks the tuned trot, which differs from the defaults', () => {
        const tuned = simulated(() => SHORT_QUICK_TROT)
        expect(tuned).toEqual(tunedPort(0))
        expect(tuned).not.toEqual(simulated(() => undefined))
    })

    it('takes a change mid-walk on the next tick', () => {
        const changed = simulated(tick => (tick < 150 ? undefined : SHORT_QUICK_TROT))
        expect(changed).toEqual(tunedPort(150))
        expect(changed.slice(0, 150)).toEqual(simulated(() => undefined).slice(0, 150))
    })
})
