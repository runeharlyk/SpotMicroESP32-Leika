import { describe, it, expect, vi, beforeEach, afterEach } from 'vitest'
import { flushSync, mount, unmount } from 'svelte'
import { get } from 'svelte/store'
import { BufferGeometry, Mesh, MeshBasicMaterial } from 'three'
import { simulation } from '../../src/lib/stores/drive'
import { GaitSettings } from '../../src/lib/platform_shared/api'
import { defaultTunings } from '../../src/lib/simulation/firmware/states'
import type { SimControls } from '../../src/lib/simulation/robot-sim'

// The view's heavy parts are stubbed: WebGL (the scene builder), the 10 MB engine download and
// the model loader. What remains is the view's own lifecycle, which is what this test is about.
const created: {
    disposed: boolean
    sceneId: string
    clips: object
    position: number[]
    joints: Record<string, number>
    controls: SimControls | undefined
}[] = []
const loads: { robotId: string; finish: () => void }[] = []
const frames: (() => boolean)[] = []

vi.mock('$lib/sceneBuilder', () => {
    class FakeSceneBuilder {
        scene = { add: () => {} }
        camera = { position: { add: () => {} } }
        orbit = { target: { add: () => {} } }
        renderer = { dispose: () => {} }
        constructor() {
            const chain = () => this
            for (const name of [
                'addRenderer',
                'addPerspectiveCamera',
                'addOrbitControls',
                'addDirectionalLight',
                'addAmbientLight',
                'addFogExp2',
                'addGroundPlane',
                'fillParent',
                'startRenderLoop',
                'stopRenderLoop'
            ])
                Object.assign(this, { [name]: chain })
        }
        addRenderCb(callback: () => boolean) {
            frames.push(callback)
            return this
        }
    }
    return { default: FakeSceneBuilder }
})

vi.mock('$lib/simulation/load', () => ({
    loadSimulation: (robot: { id: string }) =>
        new Promise(resolve => {
            loads.push({
                robotId: robot.id,
                finish: () => resolve({ mujoco: {}, scene: { id: robot.id } })
            })
        })
}))

const models: Mesh<BufferGeometry, MeshBasicMaterial>[] = []
vi.mock('$lib/utilities/model-utilities', () => ({
    cacheModelFiles: async () => {},
    loadModel: async () => {
        const model = new Mesh(new BufferGeometry(), new MeshBasicMaterial())
        const knee = {
            angle: 0,
            setJointValue: (angle: number) => knee.angle !== (knee.angle = angle)
        }
        Object.assign(model, { joints: { knee } })
        models.push(model)
        return { isErr: () => false, inner: model }
    }
}))

vi.mock('$lib/simulation/robot-sim', () => ({
    RobotSim: class {
        disposed = false
        sceneId: string
        clips = { animationStatus: () => ({ name: '', state: 0, t: 0, clampedMask: 0 }) }
        // The pose a step leaves the robot in, which a test moves.
        position = [0, 0, 0.1]
        joints = { knee: 0.5 }
        controls: SimControls | undefined = undefined
        constructor(_mujoco: unknown, scene: { id: string }) {
            this.sceneId = scene.id
            created.push(this)
        }
        setControls(controls: SimControls) {
            this.controls = controls
        }
        step() {}
        basePosition() {
            return this.position
        }
        baseQuaternion() {
            return [1, 0, 0, 0]
        }
        jointAngles() {
            return this.joints
        }
        hasFallen() {
            return false
        }
        dispose() {
            this.disposed = true
        }
    }
}))

const settle = () => new Promise(resolve => setTimeout(resolve, 0))

async function mountView() {
    const { default: SimulationView } =
        await import('../../src/lib/components/SimulationView.svelte')
    const component = mount(SimulationView, { target: document.body })
    flushSync()
    return component
}

describe('SimulationView', () => {
    beforeEach(() => {
        created.length = 0
        loads.length = 0
        models.length = 0
        frames.length = 0
        localStorage.clear()
        document.body.innerHTML = ''
        vi.stubGlobal(
            'ResizeObserver',
            class {
                observe() {}
                disconnect() {}
            }
        )
    })

    afterEach(() => vi.unstubAllGlobals())

    it('frees the simulation when the view is left before the engine finished loading', async () => {
        const component = await mountView()

        unmount(component)
        loads.forEach(load => load.finish())
        await settle()

        expect(created.every(sim => sim.disposed)).toBe(true)
    })

    it('keeps only the simulation of the robot chosen last when the choice changes mid-load', async () => {
        const component = await mountView()
        const robotChooser = document.querySelector<HTMLSelectElement>('select[name="robot"]')!
        robotChooser.value = 'yertle'
        robotChooser.dispatchEvent(new Event('change', { bubbles: true }))
        flushSync()

        loads.forEach(load => load.finish())
        await settle()

        const live = created.filter(sim => !sim.disposed)
        expect(live.map(sim => sim.sceneId)).toEqual(['yertle'])
        unmount(component)
    })

    it("frees the previous robot's model on the GPU when another robot is chosen", async () => {
        const component = await mountView()
        loads.forEach(load => load.finish())
        await settle()
        const [first] = models
        const freed = { geometry: false, material: false }
        first.geometry.addEventListener('dispose', () => (freed.geometry = true))
        first.material.addEventListener('dispose', () => (freed.material = true))

        const robotChooser = document.querySelector<HTMLSelectElement>('select[name="robot"]')!
        robotChooser.value = 'yertle'
        robotChooser.dispatchEvent(new Event('change', { bubbles: true }))
        flushSync()

        expect(freed).toEqual({ geometry: true, material: true })
        unmount(component)
    })

    it("offers the running robot's clip player to the controls, and withdraws it when the view is left", async () => {
        const component = await mountView()
        expect(get(simulation.player)).toBeNull()
        loads.forEach(load => load.finish())
        await settle()
        expect(get(simulation.player)).toBe(created[0].clips)

        unmount(component)
        expect(get(simulation.player)).toBeNull()
    })

    it("walks the controls' gait settings, and offers the defaults they tune from only while it walks the firmware's gait", async () => {
        const component = await mountView()
        expect(get(simulation.gaitDefaults)).toBeNull()
        loads.forEach(load => load.finish())
        await settle()
        expect(get(simulation.gaitDefaults)).toEqual(defaultTunings('SPOTMICRO_ESP32_MINI'))

        const tuned = GaitSettings.create({
            trot: { stride: 0.7, standRatio: 0, cadence: 2.5 },
            crawl: { stride: 0, standRatio: 0, cadence: 0 }
        })
        simulation.gaitSettings.set(tuned)
        const [frame] = frames
        frame()
        expect(created[0].controls?.gaitSettings).toEqual(tuned)

        const controllerChooser = document.querySelector<HTMLSelectElement>(
            'select[name="controller"]'
        )!
        controllerChooser.value = 'training'
        controllerChooser.dispatchEvent(new Event('change', { bubbles: true }))
        flushSync()
        loads.forEach(load => load.finish())
        await settle()
        expect(get(simulation.gaitDefaults)).toBeNull()

        unmount(component)
    })

    it('keeps the chosen robot across a reload', async () => {
        const first = await mountView()
        const robotChooser = document.querySelector<HTMLSelectElement>('select[name="robot"]')!
        robotChooser.value = 'spot_micro'
        robotChooser.dispatchEvent(new Event('change', { bubbles: true }))
        flushSync()
        unmount(first)

        loads.length = 0
        const second = await mountView()

        expect(loads.map(load => load.robotId)).toEqual(['spot_micro'])
        unmount(second)
    })

    it('falls back to the Pico when the saved robot is unknown', async () => {
        localStorage.setItem(
            'simulation_choice',
            JSON.stringify({ robot: 'hexapod', controller: 'firmware' })
        )
        const component = await mountView()

        expect(loads.map(load => load.robotId)).toEqual(['pico'])
        expect(document.querySelector<HTMLSelectElement>('select[name="robot"]')!.value).toBe(
            'pico'
        )
        unmount(component)
    })

    // The scene is drawn only on a frame that changed it, so a robot standing still stops being drawn.
    it('reports a frame as changed only when the step moved the robot', async () => {
        const component = await mountView()
        const [frame] = frames
        expect(frame()).toBe(false)
        loads.forEach(load => load.finish())
        await settle()
        const [sim] = created

        expect(frame()).toBe(true)
        expect(frame()).toBe(false)
        sim.joints = { knee: 0.6 }
        expect(frame()).toBe(true)
        expect(frame()).toBe(false)
        sim.position = [0.01, 0, 0.1]
        expect(frame()).toBe(true)
        expect(frame()).toBe(false)
        unmount(component)
    })
})
