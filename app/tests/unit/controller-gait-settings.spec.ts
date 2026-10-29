import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { flushSync, mount, unmount } from 'svelte'
import { get, readable } from 'svelte/store'
import Controls from '../../src/routes/controller/Controls.svelte'
import { GaitParameters, GaitSettings } from '../../src/lib/platform_shared/api'
import {
    FeaturesDataResponse,
    ModeData,
    ModesEnum,
    WalkGaitData,
    WalkGaits
} from '../../src/lib/platform_shared/message'
import { mode, walkGait } from '../../src/lib/stores/model-store'
import { connectionFeatures } from '../../src/lib/stores/featureFlags'
import { socket } from '../../src/lib/stores/socket'
import { driveSimulation, simulation } from '../../src/lib/stores/drive'
import { defaultTunings } from '../../src/lib/simulation/firmware/states'
import { fakeRobot, fakeStates } from './fake-robot'

type Gait = 'trot' | 'crawl'

// The full-size robot's defaults as it reports them: the Pico's 96 mm of its 176 mm step, and each gait's schedule.
const DEFAULTS = {
    trot: { stride: Math.fround(96 / 176), standRatio: 0.75, cadence: 4 },
    crawl: { stride: Math.fround(96 / 176), standRatio: Math.fround(0.85), cadence: 0.5 }
}
const REFUSAL = 'Trot cadence must be 0.25 to 6 cycles/s'

const slider = (name: string) =>
    document.body.querySelector<HTMLInputElement>(`input[aria-label="${name}"]`)
const shownValue = (gait: Gait, field: keyof GaitParameters) =>
    document.body.querySelector(`[data-testid="gait-${gait}-${field}-value"]`)?.textContent?.trim()
const button = (label: string) =>
    document.body.querySelector<HTMLButtonElement>(`button[aria-label="${label}"]`)
const text = () => (document.body.textContent ?? '').replace(/\s+/g, ' ')

/** Drags a slider to `value` and lets go of it, as a pointer does: input events while it moves, a change at the end. */
const drag = (input: HTMLInputElement, value: number) => {
    input.value = String(value)
    input.dispatchEvent(new Event('input', { bubbles: true }))
    input.dispatchEvent(new Event('change', { bubbles: true }))
    flushSync()
}

/**
 * The robot's gait settings as the firmware keeps them (settings/gait_settings.h): stored as floats, a field written
 * as 0 walks the default, a gait a write leaves out keeps what is stored, and every taken write is pushed on the topic
 * before the reply. A cadence over `refuseOver` is refused with the firmware's reason.
 */
const gaitRobot = ({ features = { settingsTopics: true, gaitSettings: true } } = {}) => {
    const states = fakeStates()
    const stored = GaitSettings.create(structuredClone(DEFAULTS))
    states.set(GaitSettings, structuredClone(stored))
    connectionFeatures.set(FeaturesDataResponse.create(features))
    const writes: GaitSettings[] = []
    let refuseOver = Infinity
    const robot = fakeRobot((name, data) => {
        if (name !== 'gaitSettings') return {}
        const written = data.gaitSettings!
        writes.push(structuredClone(written))
        for (const gait of ['trot', 'crawl'] as const) {
            const parameters = written[gait]
            if (!parameters) continue
            if (gait === 'trot' && parameters.cadence > refuseOver)
                return { statusCode: 400, errorMessage: REFUSAL }
            for (const field of ['stride', 'standRatio', 'cadence'] as const)
                stored[gait]![field] = Math.fround(parameters[field] || DEFAULTS[gait][field])
        }
        states.set(GaitSettings, structuredClone(stored))
        return {}
    })
    return {
        writes,
        states,
        sent: robot.sent,
        refuseCadenceOver: (limit: number) => (refuseOver = limit),
        /** Another client stores a change, which the robot pushes. */
        storeElsewhere: (gait: Gait, field: keyof GaitParameters, value: number) => {
            stored[gait]![field] = Math.fround(value)
            states.set(GaitSettings, structuredClone(stored))
            flushSync()
        },
        restore: () => {
            robot.restore()
            states.restore()
        }
    }
}

describe('the gait settings in the Adjustments panel', () => {
    let component: ReturnType<typeof mount> | undefined
    let robot: ReturnType<typeof gaitRobot> | undefined

    /** The controller, walking `gait` and with Adjustments open, on a robot the socket is linked to. */
    const open = (gait: WalkGaits) => {
        vi.spyOn(socket, 'subscribe').mockImplementation(readable(true).subscribe)
        mode.set(ModeData.create({ mode: ModesEnum.WALK }))
        walkGait.set(WalkGaitData.create({ gait }))
        component = mount(Controls, { target: document.body })
        flushSync()
        ;[...document.body.querySelectorAll('button')]
            .find(b => b.textContent?.trim() === 'Adjustments')!
            .click()
        flushSync()
    }

    beforeEach(() => {
        simulation.mode.set(ModesEnum.DEACTIVATED)
        simulation.gait.set(WalkGaits.TROT)
        simulation.gaitSettings.set(
            GaitSettings.create({ trot: GaitParameters.create(), crawl: GaitParameters.create() })
        )
        simulation.gaitDefaults.set(null)
    })

    afterEach(() => {
        if (component) unmount(component)
        component = undefined
        robot?.restore()
        robot = undefined
        connectionFeatures.set(null)
        document.body.innerHTML = ''
        driveSimulation(false)
        vi.restoreAllMocks()
    })

    it("shows the selected gait's settings as the robot walks them, with their ranges", () => {
        robot = gaitRobot()
        open(WalkGaits.CRAWL)
        expect(slider('Trot stride')).toBeNull()
        const standRatio = slider('Crawl stand ratio')!
        expect([standRatio.min, standRatio.max]).toEqual(['0.8', '0.95'])
        expect(shownValue('crawl', 'stride')).toBe('0.55')
        expect(shownValue('crawl', 'standRatio')).toBe('0.85')
        expect(shownValue('crawl', 'cadence')).toBe('0.50/s')
    })

    it('shows both gaits under AUTO, which walks the crawl for a short stick and the trot for a long one', () => {
        robot = gaitRobot()
        open(WalkGaits.AUTO)
        expect(slider('Trot cadence')).not.toBeNull()
        expect(slider('Crawl cadence')).not.toBeNull()
        expect([slider('Trot stand ratio')!.min, slider('Trot stand ratio')!.max]).toEqual([
            '0.5',
            '0.9'
        ])
    })

    it('writes the gait a slider is let go on, its other fields exactly as stored, and shows what the robot took', async () => {
        robot = gaitRobot()
        open(WalkGaits.TROT)
        const cadence = slider('Trot cadence')!
        cadence.value = '5.5'
        cadence.dispatchEvent(new Event('input', { bubbles: true }))
        flushSync()
        expect(shownValue('trot', 'cadence')).toBe('5.50/s')
        expect(robot.writes).toEqual([])

        cadence.dispatchEvent(new Event('change', { bubbles: true }))
        await vi.waitFor(() => expect(robot!.writes).toHaveLength(1))
        // A field written as its default is stored as 0 again, so the untouched stride keeps following the variant.
        expect(robot.writes[0]).toEqual({
            trot: { stride: DEFAULTS.trot.stride, standRatio: 0.75, cadence: Math.fround(5.5) },
            crawl: undefined
        })
        flushSync()
        expect(shownValue('trot', 'cadence')).toBe('5.50/s')
        expect(text()).not.toMatch('Changed on the robot')
    })

    it('follows a change another client stores, and writes on from it', async () => {
        robot = gaitRobot()
        open(WalkGaits.TROT)
        robot.storeElsewhere('trot', 'standRatio', 0.6)
        expect(Number(slider('Trot stand ratio')!.value)).toBeCloseTo(0.6, 6)
        expect(shownValue('trot', 'standRatio')).toBe('0.60')

        drag(slider('Trot stride')!, 0.8)
        await vi.waitFor(() => expect(robot!.writes).toHaveLength(1))
        expect(robot.writes[0].trot).toEqual({
            stride: Math.fround(0.8),
            standRatio: Math.fround(0.6),
            cadence: 4
        })
    })

    it("writes a field's default as 0, and shows the default the robot walks", async () => {
        robot = gaitRobot()
        open(WalkGaits.TROT)
        drag(slider('Trot stride')!, 0.9)
        await vi.waitFor(() => expect(shownValue('trot', 'stride')).toBe('0.90'))

        button('Default trot stride')!.click()
        await vi.waitFor(() => expect(robot!.writes).toHaveLength(2))
        expect(robot.writes[1].trot).toEqual({ stride: 0, standRatio: 0.75, cadence: 4 })
        await vi.waitFor(() => expect(shownValue('trot', 'stride')).toBe('0.55'))
        expect(text()).not.toMatch('Changed on the robot')
    })

    it("shows a refusal's reason and puts the slider back to what the robot walks", async () => {
        robot = gaitRobot()
        robot.refuseCadenceOver(5)
        open(WalkGaits.TROT)
        drag(slider('Trot cadence')!, 5.5)
        await vi.waitFor(() => expect(text()).toMatch(`Not taken: ${REFUSAL}`))
        expect(shownValue('trot', 'cadence')).toBe('4.00/s')

        drag(slider('Trot cadence')!, 3)
        await vi.waitFor(() => expect(robot!.writes).toHaveLength(2))
        expect(robot.writes[1].trot!.cadence).toBe(3)
        expect(shownValue('trot', 'cadence')).toBe('3.00/s')
        expect(text()).not.toMatch(REFUSAL)
    })

    it('shows nothing on firmware without the gait settings, and asks it for none', () => {
        robot = gaitRobot({ features: { settingsTopics: true, gaitSettings: false } })
        open(WalkGaits.AUTO)
        expect(slider('Trot stride')).toBeNull()
        expect(slider('Crawl stride')).toBeNull()
        expect(robot.states.following(GaitSettings)).toBe(false)
        expect(text()).not.toMatch('Default')
    })

    it("tunes the simulation's own settings from its robot's defaults while it is driven, and never the robot's", () => {
        robot = gaitRobot()
        open(WalkGaits.TROT)
        driveSimulation(true)
        simulation.mode.set(ModesEnum.WALK)
        simulation.gait.set(WalkGaits.TROT)
        simulation.gaitDefaults.set(GaitSettings.create(defaultTunings('SPOTMICRO_ESP32_MINI')))
        flushSync()
        expect(shownValue('trot', 'stride')).toBe('1.00')
        expect(shownValue('trot', 'cadence')).toBe('4.00/s')

        const cadence = slider('Trot cadence')!
        cadence.value = '2.5'
        cadence.dispatchEvent(new Event('input', { bubbles: true }))
        flushSync()
        expect(get(simulation.gaitSettings).trot).toEqual({
            stride: 0,
            standRatio: 0,
            cadence: 2.5
        })
        expect(shownValue('trot', 'cadence')).toBe('2.50/s')
        cadence.dispatchEvent(new Event('change', { bubbles: true }))
        drag(slider('Trot stride')!, 0.7)
        button('Default trot cadence')!.click()
        flushSync()
        expect(get(simulation.gaitSettings).trot).toEqual({
            stride: 0.7,
            standRatio: 0,
            cadence: 0
        })
        expect(shownValue('trot', 'cadence')).toBe('4.00/s')

        expect(robot.sent).not.toContain('gaitSettings')
        expect(robot.states.following(GaitSettings)).toBe(false)
    })

    it('shows no settings for a simulated robot whose controller walks a gait of its own', () => {
        open(WalkGaits.TROT)
        driveSimulation(true)
        simulation.mode.set(ModesEnum.WALK)
        flushSync()
        expect(slider('Trot stride')).toBeNull()
    })
})
