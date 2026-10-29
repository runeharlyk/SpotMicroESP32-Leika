// The app the robot serves has no 3D (vite-plugin-no-3d.ts keeps it out of the bundle): every view that would show
// it says where to find it instead, loads none of it, and still works.
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { flushSync, mount, unmount } from 'svelte'
import { get } from 'svelte/store'
import { page } from '../stubs/app-state.svelte'
import { fakeRobot, fakeSettingsRobot } from './fake-robot'
import { drivesSimulation } from '../../src/lib/stores/drive'
import {
    isWidgetConfig,
    offlineView,
    selectedView,
    views,
    type WidgetContainerConfig
} from '../../src/lib/stores/application'
import { robotClips } from '../../src/lib/animation/robot'
import { JointModel, ServoSettings } from '../../src/lib/platform_shared/api'

const loaded3D = vi.hoisted(() => [] as string[])

vi.mock('../../src/lib/build-flags', async importOriginal => ({
    ...(await importOriginal<typeof import('../../src/lib/build-flags')>()),
    EMBEDDED_BUILD: true,
    HAS_3D_VIEW: false
}))
vi.mock('../../src/lib/components/Visualization.svelte', () => {
    loaded3D.push('Visualization')
    return {}
})
vi.mock('../../src/lib/components/SimulationView.svelte', () => {
    loaded3D.push('SimulationView')
    return {}
})
vi.mock('../../src/lib/components/AnimationPreview.svelte', () => {
    loaded3D.push('AnimationPreview')
    return {}
})
vi.mock('../../src/routes/peripherals/servo/CalibrationModel.svelte', () => {
    loaded3D.push('CalibrationModel')
    return {}
})

const notes = () => document.body.querySelectorAll('[data-testid=hosted-only]').length
const text = () => (document.body.textContent ?? '').replace(/\s+/g, ' ')
const button = (label: RegExp) =>
    [...document.body.querySelectorAll('button')].find(b =>
        label.test(b.getAttribute('aria-label') ?? b.textContent?.trim() ?? '')
    )!

const threeDWidgets = (container: WidgetContainerConfig): number =>
    container.widgets.reduce(
        (count, widget) =>
            count +
            (isWidgetConfig(widget) ?
                Number(widget.component === 'Visualization' || widget.component === 'Simulation')
            :   threeDWidgets(widget)),
        0
    )

describe('the embedded build', () => {
    let component: ReturnType<typeof mount> | undefined

    beforeEach(() => (loaded3D.length = 0))

    afterEach(() => {
        if (component) unmount(component)
        component = undefined
        document.body.innerHTML = ''
        vi.restoreAllMocks()
        vi.useRealTimers()
        expect(loaded3D).toEqual([])
    })

    it.each(get(views).map(view => [view.name, view] as const))(
        'shows the controller layout %s with a note for each 3D widget, the controls driving the robot',
        async (name, view) => {
            selectedView.set(name)
            offlineView.set(name)
            const { default: Controller } = await import('../../src/routes/controller/+page.svelte')
            component = mount(Controller, { target: document.body })
            flushSync()
            expect(notes()).toBe(threeDWidgets(view.content))
            expect(get(drivesSimulation)).toBe(false)
        }
    )

    it('says the controls drive the robot where a layout would show the simulation', async () => {
        selectedView.set('Robot and simulation')
        offlineView.set('Robot and simulation')
        const { default: Controller } = await import('../../src/routes/controller/+page.svelte')
        component = mount(Controller, { target: document.body })
        flushSync()
        expect(text()).toMatch('The simulation is in the web app')
        expect(text()).toMatch('Here the controls drive the robot.')
    })

    it('calibrates with the leg diagram and a note in place of the 3D model', async () => {
        const robot = fakeSettingsRobot({
            servoSettings: ServoSettings.create({
                servos: [{ centerPwm: 306, name: 'fl' }],
                model: JointModel.create()
            })
        })
        const { default: ServoTable } =
            await import('../../src/routes/peripherals/servo/ServoTable.svelte')
        component = mount(ServoTable, { target: document.body })
        await vi.waitFor(() => expect(text()).toMatch('The 3D model is in the web app'))
        robot.restore()
    })

    it('edits and previews a clip without the 3D preview', async () => {
        robotClips.set(null)
        page.url = new URL('http://spot-micro.local/animations')
        fakeRobot(name =>
            name === 'animationListRequest' ?
                { animationList: { animations: [{ name: 'wave', builtin: true, size: 302 }] } }
            :   {}
        )
        const { default: Animations } = await import('../../src/routes/animations/+page.svelte')
        component = mount(Animations, { target: document.body })
        await vi.waitFor(() => expect(text()).toMatch('wave'))
        button(/^Edit wave$/).click()
        await vi.waitFor(() => expect(text()).toMatch('The 3D preview is in the web app'))

        vi.useFakeTimers({
            toFake: ['requestAnimationFrame', 'cancelAnimationFrame', 'performance']
        })
        button(/^Preview$/).click()
        flushSync()
        // A second of animation frames: the half-second entry from stance, then half a second into the clip.
        vi.advanceTimersByTime(1000)
        flushSync()
        const scrub = Number(
            document.body
                .querySelector('[role=slider][aria-label="Clip time"]')
                ?.getAttribute('aria-valuenow')
        )
        expect(scrub).toBeCloseTo(0.5, 1)
    })
})
