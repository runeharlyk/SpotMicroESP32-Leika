import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import { get } from 'svelte/store'
import { FeaturesDataResponse } from '../../src/lib/platform_shared/message'
import { WifiSettings, WifiStatus } from '../../src/lib/platform_shared/api'
import { notifications } from '../../src/lib/components/toasts/notifications'
import { connectionFeatures, useFeatureFlags } from '../../src/lib/stores/featureFlags'
import { apiLocation } from '../../src/lib/stores/location-store'
import { robots, type Robot } from '../../src/lib/stores/robots'
import { connectRobot, followSavedRobot, reachedAddress } from '../../src/lib/services/robot-link'
import { TopicRobot } from './topic-robot'

const PICO = '240AC40BA1F3'
const YERTLE = 'A4CF12000001'
const ip = (text: string) =>
    text.split('.').reduce((packed, octet, i) => packed + Number(octet) * 256 ** i, 0)

// The addresses that lead to a robot; any other refuses, as a name nothing answers to does.
const network = new Map<string, string>()
const dialled: string[] = []

const RealWebSocket = WebSocket
class NetworkWebSocket extends RealWebSocket {
    constructor(url: string | URL) {
        const { host } = new URL(url)
        dialled.push(host)
        super(network.get(host) ?? 'ws://localhost:1')
    }
}

const saved = (id: string, name: string, addresses: string[]): Robot => ({
    id,
    name,
    variant: 'SPOTMICRO_ESP32_MINI',
    addresses,
    lastAddress: addresses[0],
    lastSeenAt: 1
})

const addressesOf = (id: string) => get(robots).find(robot => robot.id === id)?.addresses

describe('the link to a saved robot', () => {
    const running: TopicRobot[] = []
    let stop: () => void

    // A robot on the network at each of `hosts`.
    const startRobot = async (id: string, hostname: string, localIp: string, hosts: string[]) => {
        const robot = new TopicRobot()
        robot.respond('featuresDataRequest', () => ({
            statusCode: 200,
            featuresDataResponse: FeaturesDataResponse.create({
                deviceId: id,
                robotName: id,
                hostname,
                variant: 'SPOTMICRO_ESP32_MINI'
            })
        }))
        robot.set(WifiStatus, WifiStatus.create({ localIp: ip(localIp) }))
        robot.set(WifiSettings, WifiSettings.create({ hostname }))
        const url = await robot.start()
        hosts.forEach(host => network.set(host, url))
        running.push(robot)
        return robot
    }

    beforeEach(() => {
        vi.stubGlobal('WebSocket', NetworkWebSocket)
        network.clear()
        dialled.length = 0
        useFeatureFlags()
        connectionFeatures.set(null)
        stop = followSavedRobot()
    })

    afterEach(async () => {
        stop()
        await Promise.all(running.splice(0).map(robot => robot.stop()))
        vi.unstubAllGlobals()
        vi.restoreAllMocks()
    })

    it("records the robot's IP while it is reached by its name", async () => {
        await startRobot(PICO, 'leika', '192.168.1.40', ['leika.local'])
        robots.set([saved(PICO, 'Pico', ['leika.local'])])

        connectRobot('leika.local')

        await vi.waitFor(() => expect(addressesOf(PICO)).toEqual(['leika.local', '192.168.1.40']))
        expect(get(reachedAddress)).toBe('leika.local')
    })

    it('reaches a robot renamed since at its last IP, and takes its new name', async () => {
        await startRobot(PICO, 'leika', '192.168.1.40', ['leika.local', '192.168.1.40'])
        robots.set([saved(PICO, 'Pico', ['old.local', '192.168.1.40'])])

        connectRobot('old.local')

        await vi.waitFor(() => expect(get(connectionFeatures)?.deviceId).toBe(PICO), 5000)
        expect(dialled).toEqual(['old.local', '192.168.1.40'])
        expect(get(reachedAddress)).toBe('192.168.1.40')
        await vi.waitFor(() => expect(get(apiLocation)).toBe('leika.local'))
        expect(addressesOf(PICO)).toEqual(['leika.local', '192.168.1.40'])
    })

    it('follows a rename while the link is up', async () => {
        const robot = await startRobot(PICO, 'old', '192.168.1.40', ['old.local'])
        robots.set([saved(PICO, 'Pico', ['old.local'])])
        connectRobot('old.local')
        await vi.waitFor(() => expect(addressesOf(PICO)).toEqual(['old.local', '192.168.1.40']))

        robot.set(WifiSettings, WifiSettings.create({ hostname: 'leika' }))

        await vi.waitFor(() => expect(get(apiLocation)).toBe('leika.local'))
        expect(addressesOf(PICO)).toEqual(['leika.local', '192.168.1.40'])
    })

    it('leaves another robot that answers at the last IP', async () => {
        await startRobot(YERTLE, 'yertle', '192.168.1.40', ['192.168.1.40'])
        robots.set([saved(PICO, 'Pico', ['old.local', '192.168.1.40'])])
        const warning = vi.spyOn(notifications, 'warning')

        connectRobot('old.local')

        await vi.waitFor(() => expect(warning).toHaveBeenCalledOnce(), 5000)
        expect(warning.mock.calls[0][0]).toMatch(/192\.168\.1\.40.*Pico/)
        await vi.waitFor(() => expect(dialled).toEqual(['old.local', '192.168.1.40', 'old.local']))
        expect(get(connectionFeatures)).toBeNull()
        expect(get(apiLocation)).toBe('old.local')
        expect(addressesOf(PICO)).toEqual(['old.local'])
        expect(addressesOf(YERTLE)).toEqual(['192.168.1.40'])
    })

    it('goes on to the name when another robot now has the IP it was saved by', async () => {
        await startRobot(YERTLE, 'yertle', '192.168.1.40', ['192.168.1.40'])
        await startRobot(PICO, 'leika', '192.168.1.41', ['leika.local'])
        robots.set([saved(PICO, 'Pico', ['192.168.1.40', 'leika.local'])])

        connectRobot('192.168.1.40')

        await vi.waitFor(() => expect(get(connectionFeatures)?.deviceId).toBe(PICO), 5000)
        expect(get(apiLocation)).toBe('leika.local')
        await vi.waitFor(() => expect(addressesOf(PICO)).toEqual(['leika.local', '192.168.1.41']))
    })

    it('takes the robot that answers at an address that is all the saved one had', async () => {
        await startRobot(YERTLE, 'yertle', '192.168.1.40', ['192.168.1.40'])
        robots.set([saved(PICO, 'Pico', ['192.168.1.40'])])

        connectRobot('192.168.1.40')

        await vi.waitFor(() => expect(get(connectionFeatures)?.deviceId).toBe(YERTLE))
        expect(addressesOf(PICO)).toEqual([])
    })
})
