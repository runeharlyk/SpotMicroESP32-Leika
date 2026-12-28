import { describe, it, expect, beforeEach, vi } from 'vitest'
import { get } from 'svelte/store'

// The store reads localStorage when its module loads, so each test imports a fresh copy.
async function loadRobots(saved?: unknown) {
    localStorage.clear()
    if (saved !== undefined) localStorage.setItem('robots', JSON.stringify(saved))
    vi.resetModules()
    return import('../../src/lib/stores/robots')
}

const pico = {
    deviceId: '240AC40BA1F3',
    name: 'Pico one',
    variant: 'SPOTMICRO_ESP32_MINI',
    hostname: ''
}

describe('robots', () => {
    beforeEach(() => localStorage.clear())

    it('keeps robots saved in the address-only format', async () => {
        const { robots } = await loadRobots([
            { address: '192.168.1.40', name: 'Leika', lastSeenAt: 5 }
        ])

        expect(get(robots)).toEqual([
            {
                id: null,
                name: 'Leika',
                variant: null,
                addresses: ['192.168.1.40'],
                lastAddress: '192.168.1.40',
                lastSeenAt: 5
            }
        ])
    })

    it('turns an address added by hand into the robot that answers there', async () => {
        const { robots, addRobot, identify } = await loadRobots()
        addRobot('192.168.1.40')

        identify('192.168.1.40', pico)

        expect(get(robots)).toHaveLength(1)
        expect(get(robots)[0]).toMatchObject({
            id: pico.deviceId,
            name: 'Pico one',
            variant: 'SPOTMICRO_ESP32_MINI',
            addresses: ['192.168.1.40']
        })
    })

    it('merges the same robot reached by IP and by mDNS name into one entry', async () => {
        const { robots, addRobot, identify } = await loadRobots()
        addRobot('192.168.1.40')
        identify('192.168.1.40', pico)
        addRobot('spot-micro-0ba1f3.local')

        identify('spot-micro-0ba1f3.local', pico)

        expect(get(robots)).toHaveLength(1)
        expect(get(robots)[0].addresses).toEqual(['192.168.1.40', 'spot-micro-0ba1f3.local'])
        expect(get(robots)[0].lastAddress).toBe('spot-micro-0ba1f3.local')
    })

    it('moves an address to the robot now answering there', async () => {
        const { robots, identify } = await loadRobots()
        identify('192.168.1.40', pico)

        const yertle = {
            deviceId: 'A4CF12000001',
            name: 'Yertle',
            variant: 'SPOTMICRO_YERTLE',
            hostname: ''
        }
        identify('192.168.1.40', yertle)

        expect(get(robots).map(robot => [robot.name, robot.addresses])).toEqual([
            ['Pico one', []],
            ['Yertle', ['192.168.1.40']]
        ])
    })

    it("remembers the robot's mDNS name so it can be found after its IP changes", async () => {
        const { robots, addRobot, identify } = await loadRobots()
        addRobot('192.168.1.40')

        identify('192.168.1.40', { ...pico, hostname: 'spot-micro-0ba1f3' })

        expect(get(robots)[0].addresses).toEqual(['192.168.1.40', 'spot-micro-0ba1f3.local'])
        expect(get(robots)[0].lastAddress).toBe('192.168.1.40')
    })

    it('merges an mDNS name added by hand into the robot it turns out to belong to', async () => {
        const { robots, addRobot, identify } = await loadRobots()
        addRobot('spot-micro-0ba1f3.local')

        identify('192.168.1.40', { ...pico, hostname: 'spot-micro-0ba1f3' })

        expect(get(robots)).toHaveLength(1)
        expect(get(robots)[0].addresses).toEqual(['192.168.1.40', 'spot-micro-0ba1f3.local'])
    })

    it('does not file a hostname that several robots may share under one of them', async () => {
        const { robots, identify } = await loadRobots()

        identify('192.168.1.40', { ...pico, hostname: 'spot-micro' })

        expect(get(robots)[0].addresses).toEqual(['192.168.1.40'])
    })

    it('leaves the entry unidentified when older firmware sends no device id', async () => {
        const { robots, addRobot, identify } = await loadRobots()
        addRobot('192.168.1.40')

        identify('192.168.1.40', {
            deviceId: '',
            name: '',
            variant: 'SPOTMICRO_ESP32',
            hostname: ''
        })

        expect(get(robots)).toEqual([
            expect.objectContaining({ id: null, name: '192.168.1.40', variant: 'SPOTMICRO_ESP32' })
        ])
    })

    it('remembers which firmware each robot last reported, for telling which one needs an update', async () => {
        const { robots, identify } = await loadRobots()

        identify('192.168.1.40', {
            ...pico,
            firmwareVersion: '0.3.0',
            buildTarget: 'esp32-s3-n8r2'
        })
        expect(get(robots)[0].firmware).toEqual({ version: '0.3.0', build: 'esp32-s3-n8r2' })

        identify('192.168.1.40', {
            ...pico,
            firmwareVersion: '0.3.1',
            buildTarget: 'esp32-s3-n8r2'
        })
        expect(get(robots)[0].firmware).toEqual({ version: '0.3.1', build: 'esp32-s3-n8r2' })
    })

    it('keeps the firmware it knows when a report leaves it out', async () => {
        const { robots, identify } = await loadRobots()
        identify('192.168.1.40', {
            ...pico,
            firmwareVersion: '0.3.0',
            buildTarget: 'esp32-s3-n8r2'
        })

        identify('192.168.1.40', pico)

        expect(get(robots)[0].firmware).toEqual({ version: '0.3.0', build: 'esp32-s3-n8r2' })
    })

    it('remembers whether each robot was calibrated, and says so only when it was not', async () => {
        const { robots, identify, calibrationLabel } = await loadRobots()

        identify('192.168.1.40', pico)
        expect(calibrationLabel(get(robots)[0])).toBeNull() // older firmware: unknown, not uncalibrated

        identify('192.168.1.40', { ...pico, servosCalibrated: false })
        expect(calibrationLabel(get(robots)[0])).toBe('Servos not calibrated')

        identify('192.168.1.40', pico)
        expect(get(robots)[0].servosCalibrated).toBe(false)

        identify('192.168.1.40', { ...pico, servosCalibrated: true })
        expect(calibrationLabel(get(robots)[0])).toBeNull()
    })

    it("moves a robot's .local address to the name it now reports, and leaves its IP", async () => {
        const { robots, identify, relocate } = await loadRobots()
        identify('spot-micro-0ba1f3.local', { ...pico, hostname: 'spot-micro-0ba1f3' })
        identify('192.168.1.40', pico)

        const left = relocate(pico.deviceId, 'leika.local', '192.168.1.40')

        expect(left).toEqual(['spot-micro-0ba1f3.local'])
        expect(get(robots)[0].addresses).toEqual(['leika.local', '192.168.1.40'])
        expect(relocate(pico.deviceId, 'leika.local', '192.168.1.40')).toEqual([])
    })

    it('does not take a name another saved robot holds, nor name a robot saved by its IP alone', async () => {
        const { robots, identify, relocate } = await loadRobots()
        identify('leika.local', { ...pico, deviceId: 'A4CF12000001' })
        identify('old.local', pico)
        relocate(pico.deviceId, 'leika.local', 'old.local')
        expect(get(robots).map(robot => robot.addresses)).toEqual([['leika.local'], ['old.local']])

        identify('192.168.1.41', { ...pico, deviceId: 'A4CF12000002' })
        relocate('A4CF12000002', 'spot-micro.local', '192.168.1.41')
        expect(get(robots)[2].addresses).toEqual(['192.168.1.41'])
    })

    it('keeps the last IP a robot reported, and takes it from the robot that held it', async () => {
        const { robots, identify, relocate } = await loadRobots()
        identify('192.168.1.41', { ...pico, deviceId: 'A4CF12000001' })
        identify('leika.local', pico)

        relocate(pico.deviceId, '192.168.1.40', 'leika.local')
        expect(relocate(pico.deviceId, '192.168.1.41', 'leika.local')).toEqual(['192.168.1.40'])

        expect(get(robots).map(robot => robot.addresses)).toEqual([
            [],
            ['leika.local', '192.168.1.41']
        ])
    })

    it("keeps the IP the link is up at and the access point's when the robot reports another", async () => {
        const { robots, identify, relocate } = await loadRobots()
        identify('192.168.4.1', pico)
        identify('10.0.0.1', pico)

        relocate(pico.deviceId, '192.168.1.40', '10.0.0.1')

        expect(get(robots)[0].addresses).toEqual(['192.168.4.1', '10.0.0.1', '192.168.1.40'])
        expect(get(robots)[0].lastAddress).toBe('10.0.0.1')
    })

    it('lists every known address once for discovery', async () => {
        const { addRobot, identify, savedAddresses } = await loadRobots()
        identify('192.168.1.40', pico)
        identify('spot-micro-0ba1f3.local', pico)
        addRobot('192.168.1.41')

        expect(savedAddresses()).toEqual([
            '192.168.1.40',
            'spot-micro-0ba1f3.local',
            '192.168.1.41'
        ])
    })

    it('forgets a robot with all of its addresses', async () => {
        const { robots, identify, forgetRobot } = await loadRobots()
        identify('192.168.1.40', pico)
        identify('spot-micro-0ba1f3.local', pico)

        forgetRobot(get(robots)[0])

        expect(get(robots)).toEqual([])
    })
})
