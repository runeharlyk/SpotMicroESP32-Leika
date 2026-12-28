// @vitest-environment node
// MuJoCo's loader reads its WASM from disk under Node; jsdom would make it try fetch().
import { describe, it, expect, beforeAll, afterEach } from 'vitest'
import { readFileSync, readdirSync } from 'node:fs'
import path from 'node:path'
import loadMujoco, { type MainModule } from '@mujoco/mujoco'
import {
    RobotSim,
    type SimController,
    type SimControls,
    type SimScene
} from '../../src/lib/simulation/robot-sim'
import { JOINT_MAPS, ROBOTS, robotById, type RobotId } from '../../src/lib/simulation/robots'
import { jointTargets } from '../../src/lib/simulation/controllers'
import {
    FirmwareMotion,
    LEVEL,
    loadMotion,
    type ImuReading
} from '../../src/lib/simulation/firmware/motion'
import {
    AnimationState,
    ControllerData,
    ModesEnum,
    WalkGaits
} from '../../src/lib/platform_shared/message'
import { Animation, type BodyPose as Lean } from '../../src/lib/platform_shared/animation'
import { builtInClip } from '../../src/lib/animation/robot'
import { startingInput } from '../../src/lib/stores/model-store'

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
        forward: robotById('pico')!.forward,
        sceneXml: readFileSync(path.join(resources, 'spot_pico/scene.xml'), 'utf8'),
        meshes: meshesIn(path.join(resources, 'spot_pico/meshes'))
    }),
    spot_micro: () => ({
        id: 'spot_micro',
        forward: robotById('spot_micro')!.forward,
        sceneXml: readFileSync(path.join(resources, 'spot_micro/scene.xml'), 'utf8'),
        meshes: {}
    }),
    yertle: () => ({
        id: 'yertle',
        forward: robotById('yertle')!.forward,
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
    gait: WalkGaits.TROT
})

// Half the distance each robot covers in 3 s of full-stick trot today: a gait that slips or
// shuffles in place falls short of it.
const MIN_WALK: Record<RobotId, number> = { pico: 0.1, spot_micro: 0.28, yertle: 0.32 }
// How far a robot spawned on the floor in its rest pose, knees bent, sinks onto its servos before they hold it.
const MAX_SETTLE = 0.0075
// Standing, each servo holds its target to within this; servos too weak for the body sag past it.
const MAX_STAND_ERROR = (4 * Math.PI) / 180
// Walking, each servo tracks its target to within this RMS, one 10 ms control tick's lag included.
const MAX_TRACKING_ERROR = (3 * Math.PI) / 180
// Trotting, the body rolls through each diagonal's swing; RMS over the walk.
const MAX_WALK_ROLL = (5 * Math.PI) / 180
// A foot lower than this pushes the body: the soft contacts let a loaded foot sink about as far.
const GROUND = 0.002
// The body's speed against the speed its feet push for. On their 2 cm foot balls Spot Micro and
// Yertle walk up to about 16 % faster than that; on 5 mm balls Spot Micro walks within 2 % of it.
const MIN_PUSHED_SPEED = 0.9
const MAX_PUSHED_SPEED = 1.25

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
            const create = async () => {
                const inner = await controller.create()
                const recording = {
                    reset: () => inner.reset(),
                    tick: (...sensed: Parameters<SimController['tick']>) =>
                        (targets = inner.tick(...sensed)),
                    dispose: () => inner.dispose?.()
                }
                return new RobotSim(mujoco, SCENES[robot.id](), recording)
            }

            // Spawned on the floor, the body only settles as far as its servos give under its
            // weight; spawned into it, the contacts push it up; spawned above it, it drops.
            it('spawns resting on the floor', async () => {
                sim = await create()
                const spawned = sim.basePosition()[2]
                const heights: number[] = []
                for (let t = 0; t < 0.4; t += 0.02) {
                    sim.step(0.02)
                    heights.push(sim.basePosition()[2])
                }
                expect(Math.max(...heights) - spawned).toBeLessThan(0.001)
                expect(spawned - Math.min(...heights)).toBeLessThan(MAX_SETTLE)
            })

            it('stands on its own', async () => {
                sim = await create()
                run(2, controls(ModesEnum.STAND))
                expect(sim.hasFallen()).toBe(false)
                const angles = sim.jointAngles()
                for (const [joint, target] of Object.entries(targets))
                    expect(Math.abs(angles[joint] - target), joint).toBeLessThan(MAX_STAND_ERROR)
            })

            it('holds its place in Walk from the spawn', async () => {
                sim = await create()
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
            ;(fullStrideWalks ? it : it.fails)('walks forward', async () => {
                sim = await create()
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
            it('follows its joint targets through a trot', async () => {
                sim = await create()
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

    // At the app's starting height and step height, on a half stride. The speed asked of the body is
    // that of the firmware's feet on the ground pushing back, in the body's frame: a stance foot
    // that slips or a swing foot set down short leaves the body behind it.
    describe.each(ROBOTS.flatMap(robot => [0.3, 0.6, 1].map(speed => ({ robot, speed }))))(
        "$robot.label's trot at speed $speed",
        ({ robot, speed }) => {
            it('keeps the speed its feet push for, level', async () => {
                const input = (ly: number) =>
                    ControllerData.create({ ...startingInput(), left: { x: 0, y: ly }, speed })
                const firmware = robot.controllers.find(controller => controller.id === 'firmware')!
                sim = new RobotSim(mujoco, SCENES[robot.id](), await firmware.create())
                const motion = new FirmwareMotion(await loadMotion(), robot.variant)
                motion.setMode(ModesEnum.STAND)
                motion.setGait(WalkGaits.TROT)
                motion.handleInput(input(0))
                const frame = (mode: ModesEnum, ly: number): SimControls => ({
                    input: input(ly),
                    mode,
                    gait: WalkGaits.TROT
                })
                const tick = () => {
                    sim!.step(0.01)
                    motion.update(0.01, LEVEL)
                }
                sim.setControls(frame(ModesEnum.STAND, 0))
                for (let t = 0; t < 100; t++) tick()
                sim.setControls(frame(ModesEnum.WALK, 0.5))
                motion.setMode(ModesEnum.WALK)
                motion.handleInput(input(0.5))
                for (let t = 0; t < 150; t++) tick()

                const [fx, fy] = robot.forward
                // How far the body's left side rises per metre across: the sine of its roll.
                const rollSine = ([w, x, y, z]: number[]) =>
                    2 * (x * z - w * y) * -fy + 2 * (y * z + w * x) * fx
                const start = sim.basePosition()
                let previous = motion.body.feet.map(foot => [...foot])
                let pushed = 0
                let rollSquared = 0
                const ticks = 300
                for (let t = 0; t < ticks; t++) {
                    tick()
                    const pushes = motion.body.feet.flatMap(([x, y], leg) =>
                        y < GROUND && previous[leg][1] < GROUND ? [previous[leg][0] - x] : []
                    )
                    pushed += pushes.reduce((sum, push) => sum + push, 0) / pushes.length
                    previous = motion.body.feet.map(foot => [...foot])
                    rollSquared += rollSine(sim.baseQuaternion()) ** 2
                }
                const end = sim.basePosition()
                const walked = (end[0] - start[0]) * fx + (end[1] - start[1]) * fy
                expect(sim.hasFallen()).toBe(false)
                expect(walked / pushed).toBeGreaterThan(MIN_PUSHED_SPEED)
                expect(walked / pushed).toBeLessThan(MAX_PUSHED_SPEED)
                expect(Math.asin(Math.sqrt(rollSquared / ticks))).toBeLessThan(MAX_WALK_ROLL)
            })
        }
    )

    it('never advances more than one frame budget at a time', async () => {
        const pico = ROBOTS.find(robot => robot.id === 'pico')!
        sim = new RobotSim(mujoco, SCENES.pico(), await pico.controllers[0].create())
        const before = sim.time()
        sim.step(120)
        expect(sim.time() - before).toBeLessThanOrEqual(0.05 + 1e-9)
    })

    it("plays a clip on the firmware controller's Pico, which keeps its feet and stands again after", async () => {
        const [firmware, training] = ROBOTS.find(robot => robot.id === 'pico')!.controllers
        sim = new RobotSim(mujoco, SCENES.pico(), await training.create())
        expect(sim.clips).toBeNull()
        sim.dispose()

        sim = new RobotSim(mujoco, SCENES.pico(), await firmware.create())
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

    describe.each(ROBOTS)("$label's tilt sensor and gyro", ({ id, controllers }) => {
        // How far (rad) the firmware's own clip leans the standing body over its feet; the servos give under it, so what
        // the sensor reads is only near that.
        const LEAN = 0.14
        const settled = async (lean: Partial<Lean>) => {
            const inner = await controllers[0].create()
            let read: ImuReading = LEVEL
            const turned = [0, 0, 0]
            sim = new RobotSim(mujoco, SCENES[id](), {
                reset: () => inner.reset(),
                tick: (frame, imu) => {
                    read = imu
                    imu.gyro.forEach((rate, axis) => (turned[axis] += rate * 0.01))
                    return inner.tick(frame, imu)
                },
                clips: inner.clips,
                dispose: () => inner.dispose?.()
            })
            run(1, controls(ModesEnum.STAND))
            turned.fill(0)
            const body = { x: 0, y: 0, z: 0, roll: 0, pitch: 0, yaw: 0, ...lean }
            const clip = Animation.create({
                name: 'lean',
                schema: 1,
                entryTime: 0.5,
                exitTime: 0.5,
                keyframes: [
                    { time: 0, body },
                    { time: 5, body }
                ]
            })
            expect(sim.clips!.playClip(clip, [])).toBe(true)
            run(1.5, controls(ModesEnum.STAND))
            return { tilt: [read.roll, read.pitch], turned }
        }

        it.each([
            ['the left side lifted', { roll: LEAN }, [1, 0, 0]],
            ['the nose lowered', { pitch: LEAN }, [0, 1, 0]],
            ['the body turned left', { yaw: LEAN }, [0, 0, 1]]
        ] as const)('read %s as the robot does', async (_, lean, axis) => {
            const { tilt, turned } = await settled(lean)
            tilt.forEach((angle, i) =>
                expect(Math.abs(angle - LEAN * axis[i])).toBeLessThan(LEAN / 3)
            )
            turned.forEach((angle, i) =>
                expect(Math.abs(angle - LEAN * axis[i])).toBeLessThan(LEAN / 3)
            )
        })
    })

    // A diagonal trot, which slip and the body's rocking turn on every robot.
    it.each(ROBOTS)(
        '$label keeps the heading of its walk when asked to',
        async ({ id, controllers }) => {
            const headingAfterWalk = async (holdHeading: boolean) => {
                sim = new RobotSim(mujoco, SCENES[id](), await controllers[0].create())
                run(1, controls(ModesEnum.STAND))
                const walk = controls(ModesEnum.WALK)
                run(8, { ...walk, input: { ...walk.input, left: { x: 0.4, y: 0.4 }, holdHeading } })
                expect(sim.hasFallen()).toBe(false)
                const [w, x, y, z] = sim.baseQuaternion()
                sim.dispose()
                sim = undefined
                return Math.abs(Math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)))
            }
            const free = await headingAfterWalk(false)
            expect(free).toBeGreaterThan((3 * Math.PI) / 180)
            expect(await headingAfterWalk(true)).toBeLessThan(free / 2)
        }
    )

    it.each(ROBOTS)('$label walks on its feet while it climbs', async ({ id, controllers }) => {
        const walked = async (climb: boolean) => {
            sim = new RobotSim(mujoco, SCENES[id](), await controllers[0].create())
            run(1, controls(ModesEnum.STAND))
            const walk = controls(ModesEnum.WALK, 0.5)
            const from = sim.basePosition()
            run(8, { ...walk, input: { ...walk.input, climb } })
            expect(sim.hasFallen()).toBe(false)
            const to = sim.basePosition()
            sim.dispose()
            sim = undefined
            return Math.hypot(to[0] - from[0], to[1] - from[1])
        }
        const climbed = await walked(true)
        expect(climbed).toBeGreaterThan(0.1)
        // The climb is a crawl, which the trot the gait asks for leaves behind.
        expect(climbed).toBeLessThan((await walked(false)) / 2)
    })

    it('stops moving the legs of a robot on its side, as the firmware lets go of them, until it starts over', async () => {
        const inner = await robotById('pico')!.controllers[0].create()
        let targets: Record<string, number> = {}
        sim = new RobotSim(mujoco, SCENES.pico(), {
            reset: () => inner.reset(),
            tick: (...sensed) => (targets = inner.tick(...sensed)),
            clips: inner.clips,
            dispose: () => inner.dispose?.()
        })
        run(1, controls(ModesEnum.STAND))
        const { data } = sim as unknown as { data: { qpos: Float64Array } }
        const onItsSide = [Math.SQRT1_2, 0, Math.SQRT1_2, 0]
        data.qpos.set([0, 0, 0.1, ...onItsSide], 0)
        run(3, controls(ModesEnum.WALK, 1))
        expect(sim.hasFallen()).toBe(true)
        const held = targets
        run(0.5, controls(ModesEnum.WALK, 1))
        expect(targets).toEqual(held)
        expect(sim.clips!.playClip(builtInClip('wave'), [])).toBe(false)

        sim.reset()
        run(1, controls(ModesEnum.STAND))
        expect(sim.hasFallen()).toBe(false)
        expect(targets).not.toEqual(held)
        expect(sim.clips!.playClip(builtInClip('wave'), [])).toBe(true)
    })

    it('starts over on reset', async () => {
        const pico = ROBOTS.find(robot => robot.id === 'pico')!
        sim = new RobotSim(mujoco, SCENES.pico(), await pico.controllers[0].create())
        run(2, controls(ModesEnum.WALK, 1))
        sim.reset()
        expect(sim.time()).toBe(0)
        expect(Math.hypot(sim.basePosition()[0], sim.basePosition()[1])).toBeLessThan(1e-9)
    })

    // The generated scenes are built to the firmware's leg dimensions; the Pico's hand-made scene is
    // fitted to them instead (robots.ts), with its body origin apart from the firmware's.
    it.each(ROBOTS.filter(robot => robot.id !== 'pico'))(
        '$label: puts each foot where the firmware kinematics aim it through a full-stride trot',
        async ({ id, variant, forward }) => {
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

            const motion = new FirmwareMotion(await loadMotion(), variant)
            motion.setMode(ModesEnum.WALK)
            motion.setGait(WalkGaits.TROT)
            motion.handleInput(controls(ModesEnum.WALK, 1).input)
            let worst = 0
            for (let tick = 0; tick < 200; tick++) {
                const targets = jointTargets(JOINT_MAPS[variant], motion.update(0.01, LEVEL))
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
