import { describe, expect, it } from 'vitest'
import { get, writable } from 'svelte/store'
import { APSettings, GaitSettings } from '../../src/lib/platform_shared/api'
import { FeaturesDataResponse } from '../../src/lib/platform_shared/message'
import { storedSettings, type SettingsLink } from '../../src/lib/robot/settings.svelte'
import type { Follower } from '../../src/lib/robot/watch'
import type { Watched } from '../../src/lib/transport/topics'

const STORED = GaitSettings.create({
    trot: { stride: 0.73, standRatio: 0.75, cadence: 4 },
    crawl: { stride: 0.73, standRatio: 0.85, cadence: 0.5 }
})

/** A robot with these features, whose settings topics each answer with a live value; with what it was asked for. */
const robotWith = (features: Partial<FeaturesDataResponse>) => {
    const followed: unknown[] = []
    const from = {
        follow: (topic: unknown, watcher: (state: Watched<unknown>) => void) => {
            followed.push(topic)
            watcher({
                value: topic === GaitSettings ? STORED : APSettings.create(),
                status: 'live',
                stale: false,
                failure: null
            })
            return () => {}
        }
    } as unknown as Follower
    const link: SettingsLink = {
        features: writable(FeaturesDataResponse.create(features)),
        from
    }
    return { link, followed }
}

// The gait settings came after the other settings topics: a robot that serves those but not these would answer the
// subscribe with nothing, so the app follows the gait settings only on a robot that says it serves them.
describe('the gait settings topic', () => {
    it('is followed on a robot that serves it', () => {
        const { link, followed } = robotWith({ settingsTopics: true, gaitSettings: true })
        const stop = storedSettings(GaitSettings, link).subscribe(() => {})
        expect(followed).toEqual([GaitSettings])
        expect(get(storedSettings(GaitSettings, link)).value).toEqual(STORED)
        stop()
    })

    it('names firmware with the other settings topics but not this one as too old, and asks it nothing', () => {
        const { link, followed } = robotWith({ settingsTopics: true })
        expect(get(storedSettings(GaitSettings, link))).toMatchObject({
            status: 'error',
            failure: 'too-old'
        })
        expect(get(storedSettings(APSettings, link)).status).toBe('live')
        expect(followed).toEqual([APSettings])
    })
})
