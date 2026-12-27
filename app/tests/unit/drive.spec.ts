// The controls drive either the robot or the simulation view's own robot. While the simulation is shown, its sticks,
// sliders, mode and gait must never reach the robot's command path: the stores the layout sends to the robot
// (outControllerData, mode and walkGait).
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { get } from 'svelte/store'
import {
    input,
    mode,
    outControllerData,
    startingInput,
    walkGait
} from '../../src/lib/stores/model-store'
import {
    drive,
    driveGait,
    driveMode,
    driveSimulation,
    drivenGait,
    drivenMode,
    playDrivenClip,
    simulation,
    stopDrivenClip
} from '../../src/lib/stores/drive'
import { builtInClip } from '../../src/lib/animation/robot'
import { fakeRobot } from './fake-robot'
import {
    ControllerData,
    ModeData,
    ModesEnum,
    WalkGaitData,
    WalkGaits
} from '../../src/lib/platform_shared/message'

const DEFLECTED = ControllerData.create({
    left: { x: 0.5, y: 0.4 },
    right: { x: -0.3, y: 0.2 },
    height: 0.1,
    speed: 0.9,
    s1: 0.3
})
const sticks = (data: ControllerData) => [data.left, data.right]
const CENTRED_STICKS = [
    { x: 0, y: 0 },
    { x: 0, y: 0 }
]

describe('the controls', () => {
    beforeEach(() => {
        input.set(startingInput())
        outControllerData.set(startingInput())
        simulation.input.set(startingInput())
        simulation.mode.set(ModesEnum.DEACTIVATED)
        simulation.gait.set(WalkGaits.TROT)
        mode.set(ModeData.create({ mode: ModesEnum.STAND }))
        walkGait.set(WalkGaitData.create({ gait: WalkGaits.TROT }))
    })

    afterEach(() => {
        driveSimulation(false)
        simulation.player.set(null)
        vi.restoreAllMocks()
    })

    it('start the simulated robot in Walk and leave the real one deactivated', async () => {
        vi.resetModules()
        const fresh = await import('../../src/lib/stores/drive')
        const { mode: robotMode } = await import('../../src/lib/stores/model-store')
        fresh.driveSimulation(true)
        expect(get(fresh.drivenMode)).toBe(ModesEnum.WALK)
        expect(get(robotMode).mode).toBe(ModesEnum.DEACTIVATED)
    })

    it("keep the simulation's sticks, mode and gait off the robot's command path", () => {
        driveSimulation(true)
        drive(DEFLECTED)
        driveMode(ModesEnum.WALK)
        driveGait(WalkGaits.CRAWL)
        expect(get(outControllerData)).toEqual(startingInput())
        expect(get(mode).mode).toBe(ModesEnum.STAND)
        expect(get(walkGait).gait).toBe(WalkGaits.TROT)
        expect(get(simulation.input)).toEqual(DEFLECTED)
        expect(get(simulation.mode)).toBe(ModesEnum.WALK)
        expect(get(simulation.gait)).toBe(WalkGaits.CRAWL)
        expect([get(drivenMode), get(drivenGait)]).toEqual([ModesEnum.WALK, WalkGaits.CRAWL])
    })

    it("leave the simulation's mode where it is when the robot reports another", () => {
        driveSimulation(true)
        driveMode(ModesEnum.REST)
        mode.set(ModeData.create({ mode: ModesEnum.WALK }))
        expect(get(simulation.mode)).toBe(ModesEnum.REST)
        expect(get(drivenMode)).toBe(ModesEnum.REST)
    })

    it("stop the robot when the simulation takes the controls, keeping the robot's sliders", () => {
        drive(DEFLECTED)
        driveSimulation(true)
        expect(sticks(get(outControllerData))).toEqual(CENTRED_STICKS)
        expect(get(outControllerData).height).toBe(DEFLECTED.height)
    })

    it('hand no simulation stick to the robot when they go back to it', () => {
        driveSimulation(true)
        input.update(i => ({ ...i, left: { x: 0.7, y: 0.2 }, right: { x: -0.4, y: 0 } }))
        drive(get(input))
        driveSimulation(false)
        expect(sticks(get(input))).toEqual(CENTRED_STICKS)
        expect(sticks(get(outControllerData))).toEqual(CENTRED_STICKS)
        expect(sticks(get(simulation.input))).toEqual(CENTRED_STICKS)
    })

    it("show each robot's own sliders, so neither takes the other's on its next stick", () => {
        const robotSliders = { height: 0.3, speed: 0.8, s1: 0.2 }
        const simSliders = { height: 0.9, speed: 0.1, s1: 0.6 }
        const sliders = () => {
            const { height, speed, s1 } = get(input)
            return { height, speed, s1 }
        }
        input.update(i => ({ ...i, ...robotSliders }))
        drive(get(input))

        driveSimulation(true)
        const { height, speed, s1 } = startingInput()
        expect(sliders()).toEqual({ height, speed, s1 })
        input.update(i => ({ ...i, ...simSliders }))
        drive(get(input))

        driveSimulation(false)
        expect(sliders()).toEqual(robotSliders)
        input.update(i => ({ ...i, left: { x: 0.5, y: 0 } }))
        drive(get(input))
        expect(get(outControllerData)).toMatchObject({ ...robotSliders, left: { x: 0.5, y: 0 } })

        driveSimulation(true)
        expect(sliders()).toEqual(simSliders)
    })

    it('send a copy, so a later change of the controls reaches no robot until driven', () => {
        input.set(structuredClone(DEFLECTED))
        drive(get(input))
        get(input).left!.x = -1
        expect(get(outControllerData).left).toEqual(DEFLECTED.left)
    })

    it("play and stop the simulation's clips without asking the robot", async () => {
        const robot = fakeRobot(() => ({}))
        const player = { playClip: vi.fn(() => true), stopClip: vi.fn(), animationStatus: vi.fn() }
        simulation.player.set(player)
        driveSimulation(true)
        const params = [{ id: 1, value: 1.5 }]
        await playDrivenClip('wave', params)
        await stopDrivenClip()
        expect(player.playClip).toHaveBeenCalledWith(builtInClip('wave'), params)
        expect(player.stopClip).toHaveBeenCalledOnce()
        expect(robot.sent).toEqual([])
    })

    it('pass on the simulated robot refusing a clip, and never ask the robot while it loads', async () => {
        const robot = fakeRobot(() => ({}))
        driveSimulation(true)
        await expect(playDrivenClip('wave', [])).rejects.toThrow('plays no clips')
        await stopDrivenClip()
        simulation.player.set({
            playClip: () => false,
            stopClip: () => {},
            animationStatus: vi.fn()
        })
        await expect(playDrivenClip('wave', [])).rejects.toThrow('Stand up first')
        expect(robot.sent).toEqual([])
    })

    it('ask the robot to play and stop a clip while they drive it', async () => {
        const played: unknown[] = []
        const robot = fakeRobot((name, data) => {
            if (name === 'animationPlay') played.push(data.animationPlay)
            return {}
        })
        const player = { playClip: vi.fn(() => true), stopClip: vi.fn(), animationStatus: vi.fn() }
        simulation.player.set(player)
        await playDrivenClip('sit', [])
        await stopDrivenClip()
        expect(played).toEqual([{ name: 'sit', params: [] }])
        expect(robot.sent).toEqual(['animationPlay', 'animationStop'])
        expect(player.playClip).not.toHaveBeenCalled()
    })

    it('drive the robot when the simulation is not shown', () => {
        drive(DEFLECTED)
        driveMode(ModesEnum.WALK)
        driveGait(WalkGaits.AUTO)
        expect(get(outControllerData)).toEqual(DEFLECTED)
        expect(get(mode).mode).toBe(ModesEnum.WALK)
        expect(get(walkGait).gait).toBe(WalkGaits.AUTO)
        expect(get(simulation.input)).toEqual(startingInput())
        expect(get(simulation.mode)).toBe(ModesEnum.DEACTIVATED)
    })
})
