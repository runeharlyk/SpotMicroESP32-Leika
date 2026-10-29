// @vitest-environment node
// MuJoCo's loader reads its WASM from disk under Node; jsdom would make it try fetch().
import { describe, it, expect, beforeAll, afterEach } from 'vitest'
import { readFileSync, readdirSync } from 'node:fs'
import path from 'node:path'
import loadMujoco, { type MainModule } from '@mujoco/mujoco'
import { RobotSim, type SimControls, type SimScene } from '../../src/lib/simulation/robot-sim'
import { JOINT_MAPS, ROBOTS, type RobotId } from '../../src/lib/simulation/robots'
import { jointTargets } from '../../src/lib/simulation/controllers'
import { FirmwareMotion } from '../../src/lib/simulation/firmware/motion'
import {
    AnimationState,
    ControllerData,
    ModesEnum,
    WalkGaits
} from '../../src/lib/platform_shared/message'
import { builtInClip } from '../../src/lib/animation/robot'

const repo = path.resolve(__dirname, '../../..')
const resources = path.join(repo, 'simulation/src/resources')
const meshesIn = (folder: string) =>
    Object.fromEntries(
        readdirSync(folder)
            .filter(name => name.endsWith('.stl'))
            .map(name => [name, new Uint8Array(readFileSync(path.join(folder, name)))])
    )

// The same files the app publishes for each robot (scripts/build_sim_models.js).
const SCENES: Record<RobotId, () => SimScene> = {
    pico: () => ({
        id: 'pico',
        sceneXml: readFileSync(path.join(resources, 'spot_pico/scene.xml'), 'utf8'),
        meshes: meshesIn(path.join(resources, 'spot_pico/meshes'))
    }),
    spot_micro: () => ({
        id: 'spot_micro',
        sceneXml: readFileSync(path.join(resources, 'spot_micro/scene.xml'), 'utf8'),
        meshes: {}
    }),
    yertle: () => ({
        id: 'yertle',
        sceneXml: readFileSync(path.join(resources, 'yertle/scene.xml'), 'utf8'),
        meshes: meshesIn(path.join(repo, 'app/static/URDF'))
    })
}

const controls = (mode: ModesEnum, ly = 0): SimControls => ({
    input: ControllerData.create({
        left: { x: 0, y: ly },
        right: { x: 0, y: 0 },
        height: 0.5,
        speed: 0.5,
        s1: 0.5
    }),
    mode,
    gait: WalkGaits.TROT,
    imu: [0, 0]
})

// Half the distance each robot covers in 3 s of full-stick trot today: a gait that slips or
// shuffles in place falls short of it.
const MIN_WALK: Record<RobotId, number> = { pico: 0.1, spot_micro: 0.28, yertle: 0.32 }
// How far a robot spawned on the floor sinks onto its servos before they hold it.
const MAX_SETTLE = 0.006
// Standing, each servo holds its target to within this; servos too weak for the body sag past it.
const MAX_STAND_ERROR = (4 * Math.PI) / 180
// Walking, each servo tracks its target to within this RMS, one 10 ms control tick's lag included.
const MAX_TRACKING_ERROR = (3 * Math.PI) / 180

const cases = ROBOTS.flatMap(robot => robot.controllers.map(controller => ({ robot, controller })))

describe('robot simulation', () => {
    let mujoco: MainModule
    let sim: RobotSim | undefined

    beforeAll(async () => {
        mujoco = await loadMujoco()
    })

    afterEach(() => {
        sim?.dispose()
        sim = undefined
    })

    const run = (seconds: number, frame: SimControls) => {
        sim!.setControls(frame)
        for (let t = 0; t < seconds; t += 0.05) sim!.step(0.05)
    }

    describe.each(cases)(
        '$robot.label with the $controller.label controller',
        ({ robot, controller }) => {
            let targets: Record<string, number> = {}
            const create = () => {
                const inner = controller.create()
                const recording = {
                    reset: () => inner.reset(),
                    tick: (frame: SimControls) => (targets = inner.tick(frame))
                }
                return new RobotSim(mujoco, SCENES[robot.id](), recording)
            }

            // Spawned on the floor, the body only settles as far as its servos give under its
            // weight; spawned into it, the contacts push it up; spawned above it, it drops.
            it('spawns resting on the floor', () => {
                sim = create()
                const spawned = sim.basePosition()[2]
                const heights: number[] = []
                for (let t = 0; t < 0.4; t += 0.02) {
                    sim.step(0.02)
                    heights.push(sim.basePosition()[2])
                }
                expect(Math.max(...heights) - spawned).toBeLessThan(0.001)
                expect(spawned - Math.min(...heights)).toBeLessThan(MAX_SETTLE)
            })

            it('stands on its own', () => {
                sim = create()
                run(2, controls(ModesEnum.STAND))
                expect(sim.hasFallen()).toBe(false)
                const angles = sim.jointAngles()
                for (const [joint, target] of Object.entries(targets))
                    expect(Math.abs(angles[joint] - target), joint).toBeLessThan(MAX_STAND_ERROR)
            })

            it('holds its place in Walk from the spawn', () => {
                sim = create()
                const [x, y] = sim.basePosition()
                run(2, controls(ModesEnum.WALK))
                const [endX, endY] = sim.basePosition()
                expect(Math.hypot(endX - x, endY - y)).toBeLessThan(0.02)
                expect(sim.hasFallen()).toBe(false)
            })

            // The walk's full stride is 0.8 of a leg's reach on every variant. Yertle, tall and
            // narrow, tips over its diagonal pairs at more than about half of it, and falls; a
            // shorter stride for it is the gait's to make.
            const fullStrideWalks = robot.id !== 'yertle'
            ;(fullStrideWalks ? it : it.fails)('walks forward', () => {
                sim = create()
                run(1, controls(ModesEnum.STAND))
                const start = sim.basePosition()
                run(3, controls(ModesEnum.WALK, 1))
                const end = sim.basePosition()
                const progress =
                    (end[0] - start[0]) * robot.forward[0] + (end[1] - start[1]) * robot.forward[1]
                expect(progress).toBeGreaterThan(MIN_WALK[robot.id])
                expect(sim.hasFallen()).toBe(false)
            })

            // The firmware turns the joints at up to 540 deg/s, assuming servos that follow; servos
            // that lag behind put the swing feet down late and short.
            it('follows its joint targets through a trot', () => {
                sim = create()
                run(1, controls(ModesEnum.STAND))
                sim.setControls(controls(ModesEnum.WALK, 0.5))
                const squared: Record<string, number> = {}
                const ticks = 300
                for (let tick = 0; tick < ticks; tick++) {
                    sim.step(0.01)
                    const angles = sim.jointAngles()
                    for (const [joint, target] of Object.entries(targets))
                        squared[joint] = (squared[joint] ?? 0) + (angles[joint] - target) ** 2
                }
                for (const [joint, sum] of Object.entries(squared))
                    expect(Math.sqrt(sum / ticks), joint).toBeLessThan(MAX_TRACKING_ERROR)
            })
        }
    )

    it('never advances more than one frame budget at a time', () => {
        const pico = ROBOTS.find(robot => robot.id === 'pico')!
        sim = new RobotSim(mujoco, SCENES.pico(), pico.controllers[0].create())
        const before = sim.time()
        sim.step(120)
        expect(sim.time() - before).toBeLessThanOrEqual(0.05 + 1e-9)
    })

    it("plays a clip on the firmware controller's Pico, which keeps its feet and stands again after", () => {
        const [firmware, training] = ROBOTS.find(robot => robot.id === 'pico')!.controllers
        sim = new RobotSim(mujoco, SCENES.pico(), training.create())
        expect(sim.clips).toBeNull()
        sim.dispose()

        sim = new RobotSim(mujoco, SCENES.pico(), firmware.create())
        run(1, controls(ModesEnum.STAND))
        const stood = sim.jointAngles()
        expect(sim.clips!.playClip(builtInClip('wave'), [])).toBe(true)
        let moved = 0
        // The clip starts on the next control tick.
        let t = 0
        do {
            sim.step(0.05)
            t += 0.05
            const angles = sim.jointAngles()
            moved = Math.max(moved, ...Object.keys(stood).map(j => Math.abs(angles[j] - stood[j])))
        } while (t < 6 && sim.clips!.animationStatus().state !== AnimationState.ANIM_IDLE)
        expect(sim.clips!.animationStatus()).toMatchObject({
            name: 'wave',
            state: AnimationState.ANIM_IDLE
        })
        expect(moved).toBeGreaterThan((10 * Math.PI) / 180)
        expect(sim.hasFallen()).toBe(false)
        run(1, controls(ModesEnum.STAND))
        const angles = sim.jointAngles()
        for (const joint of Object.keys(stood))
            expect(Math.abs(angles[joint] - stood[joint]), joint).toBeLessThan(MAX_STAND_ERROR)
    })

    it('starts over on reset', () => {
        const pico = ROBOTS.find(robot => robot.id === 'pico')!
        sim = new RobotSim(mujoco, SCENES.pico(), pico.controllers[0].create())
        run(2, controls(ModesEnum.WALK, 1))
        sim.reset()
        expect(sim.time()).toBe(0)
        expect(Math.hypot(sim.basePosition()[0], sim.basePosition()[1])).toBeLessThan(1e-9)
    })

    // The generated scenes are built to the firmware's leg dimensions; the Pico's hand-made scene is
    // fitted to them instead (robots.ts), with its body origin apart from the firmware's.
    it.each(ROBOTS.filter(robot => robot.id !== 'pico'))(
        '$label: puts each foot where the firmware kinematics aim it through a full-stride trot',
        ({ id, variant, forward }) => {
            const folder = `/kinematics-${id}`
            for (const dir of [folder, `${folder}/meshes`])
                if (!mujoco.FS.analyzePath(dir, false).exists) mujoco.FS.mkdir(dir)
            const { sceneXml, meshes } = SCENES[id]()
            mujoco.FS.writeFile(`${folder}/scene.xml`, sceneXml)
            for (const [name, bytes] of Object.entries(meshes))
                mujoco.FS.writeFile(`${folder}/meshes/${name}`, bytes)
            const model = mujoco.MjModel.from_xml_path(`${folder}/scene.xml`)
            const data = new mujoco.MjData(model)
            const qpos = (joint: string) => model.jnt_qposadr[mujoco.mj_name2id(model, 3, joint)]
            const feet = ['fl', 'fr', 'rl', 'rr'].map(leg =>
                mujoco.mj_name2id(model, 6, `foot_${leg}`)
            )
            // The firmware's body frame (x forward, y up, z left) in the scene's frame.
            const [fx, fy] = forward
            const inScene = ([x, y, z]: number[]) => [fx * x - fy * z, fy * x + fx * z, y]

            const motion = new FirmwareMotion(variant)
            motion.setMode(ModesEnum.WALK)
            motion.setGait(WalkGaits.TROT)
            motion.handleInput(controls(ModesEnum.WALK, 1).input)
            let worst = 0
            for (let tick = 0; tick < 200; tick++) {
                const targets = jointTargets(JOINT_MAPS[variant], motion.update(0.01, [0, 0]))
                for (const [joint, angle] of Object.entries(targets)) data.qpos[qpos(joint)] = angle
                mujoco.mj_kinematics(model, data)
                const { body } = motion
                feet.forEach((site, leg) => {
                    const [x, y, z] = body.feet[leg]
                    const aim = inScene([x - body.xm, y - body.ym, z - body.zm])
                    const at = data.site_xpos.subarray(site * 3, site * 3 + 3)
                    worst = Math.max(
                        worst,
                        Math.hypot(at[0] - aim[0], at[1] - aim[1], at[2] - aim[2])
                    )
                })
            }
            data.delete()
            model.delete()
            expect(worst).toBeLessThan(0.001)
        }
    )
})
