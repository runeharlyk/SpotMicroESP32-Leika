<script lang="ts">
    import { onDestroy, onMount } from 'svelte'
    import { get } from 'svelte/store'
    import { Group, Mesh, Quaternion, Vector3 } from 'three'
    import type { URDFRobot } from 'urdf-loader'
    import SceneBuilder from '$lib/sceneBuilder'
    import { reportedVariant, variants } from '$lib/stores'
    import { simulation } from '$lib/stores/drive'
    import { persistentStore } from '$lib/utilities'
    import { cacheModelFiles, loadModel } from '$lib/utilities/model-utilities'
    import { loadSimulation } from '$lib/simulation/load'
    import { RobotSim } from '$lib/simulation/robot-sim'
    import { defaultTunings } from '$lib/simulation/firmware/states'
    import { FirmwareController } from '$lib/simulation/controllers'
    import { resolveChoice, ROBOTS, type SimChoice } from '$lib/simulation/robots'
    import LoadError from './LoadError.svelte'
    import type { AnimationStatus } from '$lib/platform_shared/message'

    // The shipped firmware enables no IMU (esp32/features.ini), so Peripherals reports zero tilt.
    const IMU_ANGLES: [number, number] = [0, 0]
    // The 3D view draws models ten times their size in metres; the simulation matches it.
    const MODEL_SCALE = 10

    let canvas: HTMLCanvasElement
    let status = $state<'loading' | 'running' | 'error'>('loading')
    let error = $state<unknown>()
    let fallen = $state(false)
    let engineReady = $state(false)
    const savedChoice = persistentStore<Partial<SimChoice> | null>('simulation_choice', null)
    let chosen = $state(resolveChoice(get(savedChoice), get(reportedVariant)))

    const sceneManager = new SceneBuilder()
    let resize: ResizeObserver | undefined
    let sim: RobotSim | undefined
    let robot: URDFRobot | undefined
    let lastFrame = 0
    let destroyed = false
    let latestLoad = 0
    const followed = new Vector3()
    const robotWorld = new Vector3()

    async function loadRobotModel(variant: (typeof variants)[keyof typeof variants]) {
        await cacheModelFiles(variant.stl)
        const result = await loadModel(variant.model, variant.modelYaw)
        if (result.isErr()) throw new Error(result.inner)
        return result.inner
    }

    // A load that another choice, or leaving the view, overtook builds nothing.
    const overtaken = (load: number) => destroyed || load !== latestLoad

    async function start() {
        const load = ++latestLoad
        const { robot: definition, controller } = chosen
        const variant = variants[definition.variant]
        sim?.dispose()
        sim = undefined
        simulation.player.set(null)
        simulation.animationStatus.set(null)
        simulation.gaitDefaults.set(null)
        removeModel()
        fallen = false
        status = 'loading'
        try {
            const [{ mujoco, scene }, model] = await Promise.all([
                loadSimulation(definition),
                loadRobotModel(variant)
            ])
            if (overtaken(load)) return
            const driver = controller.create()
            sim = new RobotSim(mujoco, scene, driver)
            simulation.player.set(sim.clips)
            // The training controller walks its own gait, which the gait settings do not tune.
            simulation.gaitDefaults.set(
                driver instanceof FirmwareController ? defaultTunings(definition.variant) : null
            )
            placeRobot(model, variant.modelYaw)
            lastFrame = performance.now()
            engineReady = true
            status = 'running'
        } catch (cause) {
            if (overtaken(load)) return
            error = cause
            status = 'error'
        }
    }

    function choose(choice: Partial<SimChoice>) {
        chosen = resolveChoice(choice, undefined)
        savedChoice.set({ robot: chosen.robot.id, controller: chosen.controller.id })
        void start()
    }

    /**
     * The robot sits in a group that maps MuJoCo's Z-up world, in metres, onto the scene the same
     * way the 3D view turns and scales its models, so MuJoCo's base pose can be copied onto it as is.
     */
    function placeRobot(model: URDFRobot, modelYaw: number) {
        const world = new Group()
        world.rotation.set(-Math.PI / 2, 0, Math.PI / 2 + modelYaw)
        world.scale.setScalar(MODEL_SCALE)
        model.rotation.set(0, 0, 0)
        model.scale.setScalar(1)
        world.add(model)
        sceneManager.scene.add(world)
        robot = model
        followed.set(0, 0, 0)
    }

    // Detaching a model leaves its buffers on the GPU; each switch loads a fresh one.
    function removeModel() {
        robot?.parent?.removeFromParent()
        robot?.traverse(part => {
            if (!(part instanceof Mesh)) return
            part.geometry.dispose()
            for (const material of [part.material].flat()) material.dispose()
        })
        robot = undefined
    }

    const lastPosition = new Vector3()
    const lastQuaternion = new Quaternion()

    // Whether the step moved the robot: a robot standing still in the physics leaves the scene undrawn.
    function frame() {
        if (!sim || !robot) return false
        const now = performance.now()
        sim.setControls({
            input: get(simulation.input),
            mode: get(simulation.mode),
            gait: get(simulation.gait),
            imu: IMU_ANGLES,
            gaitSettings: get(simulation.gaitSettings)
        })
        sim.step((now - lastFrame) / 1000)
        lastFrame = now
        if (sim.clips) showClipStatus(sim.clips.animationStatus())

        const [x, y, z] = sim.basePosition()
        const [w, qx, qy, qz] = sim.baseQuaternion()
        lastPosition.copy(robot.position)
        lastQuaternion.copy(robot.quaternion)
        robot.position.set(x, y, z)
        robot.quaternion.set(qx, qy, qz, w)
        let moved = !robot.position.equals(lastPosition) || !robot.quaternion.equals(lastQuaternion)
        for (const [name, angle] of Object.entries(sim.jointAngles())) {
            moved = robot.joints[name]?.setJointValue(angle) || moved
        }
        followRobot()

        const hasFallen = sim.hasFallen()
        if (hasFallen !== fallen) fallen = hasFallen
        return moved
    }

    function showClipStatus(next: AnimationStatus) {
        const shown = get(simulation.animationStatus)
        if (
            !shown ||
            next.name !== shown.name ||
            next.state !== shown.state ||
            next.t !== shown.t ||
            next.clampedMask !== shown.clampedMask
        )
            simulation.animationStatus.set(next)
    }

    // The camera travels with the robot, so a walking robot stays in view at the chosen angle.
    function followRobot() {
        robot!.getWorldPosition(robotWorld)
        robotWorld.y = 0
        const delta = robotWorld.clone().sub(followed)
        sceneManager.camera.position.add(delta)
        sceneManager.orbit.target.add(delta)
        followed.copy(robotWorld)
    }

    const reset = () => {
        sim?.reset()
        lastFrame = performance.now()
    }

    onMount(() => {
        sceneManager
            .addRenderer({ antialias: true, canvas, alpha: true })
            .addPerspectiveCamera({ x: -0.5, y: 0.5, z: 1 })
            .addOrbitControls(0.5, 20, false)
            .addDirectionalLight({ x: 10, y: 20, z: 10, color: 0xffffff, intensity: 3 })
            .addAmbientLight({ color: 0xffffff, intensity: 0.5 })
            .addFogExp2(0xcccccc, 0.015)
            .addGroundPlane()
            .fillParent()
            .addRenderCb(frame)
            .startRenderLoop()

        const parent = canvas.parentElement
        if (parent) {
            resize = new ResizeObserver(() => sceneManager.fillParent())
            resize.observe(parent)
        }
        void start()
    })

    onDestroy(() => {
        destroyed = true
        simulation.player.set(null)
        simulation.animationStatus.set(null)
        simulation.gaitDefaults.set(null)
        sceneManager.stopRenderLoop()
        sceneManager.renderer?.dispose()
        resize?.disconnect()
        sim?.dispose()
        removeModel()
    })
</script>

<div class="relative h-full w-full">
    <canvas bind:this={canvas}></canvas>

    <div class="bg-base-100/70 rounded-box absolute top-2 left-2 flex flex-col gap-1 p-2 text-xs">
        <select
            name="robot"
            aria-label="Simulated robot"
            class="select select-xs"
            value={chosen.robot.id}
            onchange={event => choose({ robot: event.currentTarget.value as SimChoice['robot'] })}
        >
            {#each ROBOTS as candidate (candidate.id)}
                <option value={candidate.id}>{candidate.label}</option>
            {/each}
        </select>
        <select
            name="controller"
            aria-label="Controller"
            class="select select-xs"
            value={chosen.controller.id}
            disabled={chosen.robot.controllers.length < 2}
            onchange={event =>
                choose({
                    robot: chosen.robot.id,
                    controller: event.currentTarget.value as SimChoice['controller']
                })}
        >
            {#each chosen.robot.controllers as candidate (candidate.id)}
                <option value={candidate.id}>{candidate.label}</option>
            {/each}
        </select>
        <span class="opacity-70">Physics approximate</span>
    </div>

    {#if status === 'loading'}
        <div class="absolute inset-0 flex flex-col items-center justify-center gap-2">
            <span class="loading loading-spinner loading-lg text-primary"></span>
            <span class="text-sm">
                {engineReady ?
                    `Loading ${chosen.robot.label}`
                :   'Loading the physics engine (10 MB)'}
            </span>
        </div>
    {:else if status === 'error'}
        <div class="absolute inset-x-4 top-12">
            <LoadError {error} retry={start} />
        </div>
    {:else if fallen}
        <div
            role="status"
            class="bg-base-100/80 rounded-box absolute top-12 left-1/2 flex -translate-x-1/2 items-center gap-3 px-3 py-2 text-sm"
        >
            The {chosen.robot.label} fell over
            <button class="btn btn-sm btn-primary" onclick={reset}>Reset</button>
        </div>
    {/if}
</div>
