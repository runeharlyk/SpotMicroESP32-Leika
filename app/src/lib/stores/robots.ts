import { get } from 'svelte/store'
import { persistentStore } from '$lib/utilities'

export interface Robot {
    /** Factory MAC reported by the robot; null until the robot has answered at one of its addresses. */
    id: string | null
    name: string
    variant: string | null
    addresses: string[]
    lastAddress: string
    lastSeenAt: number | null
    /** What the robot last reported running; absent for a robot saved before it was recorded. */
    firmware?: { version: string; build: string }
    /** Whether its servo centres were calibrated; absent until firmware that reports it answered. */
    servosCalibrated?: boolean
}

export interface RobotIdentity {
    deviceId: string
    name: string
    variant: string
    hostname: string
    firmwareVersion?: string
    buildTarget?: string
    servosCalibrated?: boolean
}

/**
 * The robot's mDNS name, when it is provably this board's: the factory default embeds the last
 * six hex digits of the device id, whereas a name like "spot-micro" may be shared by several robots.
 */
const ownMdnsName = ({ deviceId, hostname }: RobotIdentity) =>
    hostname && hostname.toLowerCase().includes(deviceId.slice(-6).toLowerCase()) ?
        `${hostname.toLowerCase()}.local`
    :   null

type AddressOnlyRobot = { address: string; name: string; lastSeenAt: number | null }

const upgrade = (saved: Robot | AddressOnlyRobot): Robot =>
    'address' in saved ?
        {
            id: null,
            name: saved.name,
            variant: null,
            addresses: [saved.address],
            lastAddress: saved.address,
            lastSeenAt: saved.lastSeenAt
        }
    :   saved

export const robots = persistentStore<Robot[]>('robots', [])
robots.update(list => (list as (Robot | AddressOnlyRobot)[]).map(upgrade))

/** Default third octet to sweep, remembered so the next sweep starts where the last one did. */
export const subnetPrefix = persistentStore('subnet_prefix', '192.168.1.')

export const robotKey = (robot: Robot) => robot.id ?? robot.lastAddress

const VARIANT_LABELS: Record<string, string> = {
    SPOTMICRO_ESP32: 'Spot Micro',
    SPOTMICRO_ESP32_MINI: 'Spot Micro Mini / Pico',
    SPOTMICRO_YERTLE: 'Yertle'
}

export const firmwareLabel = ({ firmware }: Robot) =>
    firmware ? [firmware.version, firmware.build].filter(Boolean).join(' on ') : null

export const calibrationLabel = ({ servosCalibrated }: Robot) =>
    servosCalibrated === false ? 'Servos not calibrated' : null

export const variantLabel = (variant: string | null) =>
    variant ? (VARIANT_LABELS[variant.replace(/_V\d+$/, '')] ?? variant) : null

export const savedAddresses = () => [...new Set(get(robots).flatMap(robot => robot.addresses))]

export const addRobot = (address: string) => {
    if (savedAddresses().includes(address)) return
    robots.update(list => [
        ...list,
        {
            id: null,
            name: address,
            variant: null,
            addresses: [address],
            lastAddress: address,
            lastSeenAt: null
        }
    ])
}

const withoutAddress = (robot: Robot, address: string): Robot => {
    const addresses = robot.addresses.filter(known => known !== address)
    const lastAddress = robot.lastAddress === address ? (addresses[0] ?? '') : robot.lastAddress
    return { ...robot, addresses, lastAddress }
}

/**
 * Records which robot answered at an address. The address leaves any robot that held it before,
 * so an IP handed to another robot by DHCP follows the robot that now owns it.
 */
export const identify = (address: string, identity: RobotIdentity) => {
    if (!identity.deviceId) {
        robots.update(list =>
            list.map(robot =>
                robot.addresses.includes(address) ?
                    { ...robot, variant: identity.variant || robot.variant }
                :   robot
            )
        )
        return
    }

    // Addresses proven to reach this robot leave any entry that held them before.
    const proven = [...new Set([address, ownMdnsName(identity) ?? address])]

    robots.update(list => {
        const known = list.find(robot => robot.id === identity.deviceId)
        const identified: Robot = {
            id: identity.deviceId,
            name: identity.name || known?.name || address,
            variant: identity.variant || known?.variant || null,
            addresses: [
                ...(known?.addresses.filter(held => !proven.includes(held)) ?? []),
                ...proven
            ],
            lastAddress: address,
            lastSeenAt: Date.now(),
            firmware:
                identity.firmwareVersion ?
                    { version: identity.firmwareVersion, build: identity.buildTarget ?? '' }
                :   known?.firmware,
            servosCalibrated: identity.servosCalibrated ?? known?.servosCalibrated
        }

        let placed = false
        const next: Robot[] = []
        for (const robot of list) {
            const replacesThis =
                robot.id === identity.deviceId ||
                (robot.id === null && robot.addresses.some(held => proven.includes(held)))
            if (replacesThis) {
                if (!placed) next.push(identified)
                placed = true
                continue
            }
            const stripped = proven.reduce(withoutAddress, robot)
            if (stripped.id !== null || stripped.addresses.length) next.push(stripped)
        }
        if (!placed) next.push(identified)
        return next
    })
}

const MDNS_NAME = /^[^.:]+\.local$/i
// Not 192.168.4.1, where every robot answers on its own access point.
const STATION_IP = /^(?!192\.168\.4\.1$)\d{1,3}(\.\d{1,3}){3}$/

/**
 * Moves a saved robot to the mDNS name or the IP it says it now has, in place of the ones it had; returns those. The
 * IP the link is up at stays, as a robot with an access point has two. A name is only taken in place of another, and
 * not from another saved robot, since several robots may share one.
 */
export const relocate = (id: string, address: string, reachedAt: string): string[] => {
    const list = get(robots)
    const robot = list.find(saved => saved.id === id)
    if (!robot) return []
    const isName = MDNS_NAME.test(address)
    if (!isName && !STATION_IP.test(address)) return []

    const left = robot.addresses.filter(
        held =>
            held !== address &&
            (isName ? MDNS_NAME.test(held) : STATION_IP.test(held) && held !== reachedAt)
    )
    const heldByAnother = list.some(saved => saved !== robot && saved.addresses.includes(address))
    if (isName && (!left.length || heldByAnother)) return []
    if (!left.length && robot.addresses.includes(address)) return []

    const addresses = robot.addresses.map(held => (left.includes(held) ? address : held))
    const moved: Robot = {
        ...robot,
        addresses: [...new Set([...addresses, address])],
        lastAddress: left.includes(robot.lastAddress) ? address : robot.lastAddress
    }
    robots.set(list.map(saved => (saved === robot ? moved : withoutAddress(saved, address))))
    return left
}

export const forgetRobot = (forgotten: Robot) =>
    robots.update(list => list.filter(robot => robotKey(robot) !== robotKey(forgotten)))

export const markSeen = (address: string) =>
    robots.update(list =>
        list.map(robot =>
            robot.addresses.includes(address) ? { ...robot, lastSeenAt: Date.now() } : robot
        )
    )
