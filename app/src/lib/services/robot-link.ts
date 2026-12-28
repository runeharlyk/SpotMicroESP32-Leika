import { derived, get, writable, type Readable } from 'svelte/store'
import { notifications } from '$lib/components/toasts/notifications'
import { WifiSettings, WifiStatus } from '$lib/platform_shared/api'
import { watch } from '$lib/robot/watch'
import { apiLocation, robotSocketUrl } from '$lib/stores/location-store'
import { identify, relocate, robots, type RobotIdentity } from '$lib/stores/robots'
import { socket } from '$lib/stores/socket'
import { uint32ToIp } from '$lib/utilities'

const NOTICE_MS = 20000

/** The robot the link is meant for; null for an address no identified robot is saved under. */
let wantedId: string | null = null
/** The robot that answered on the link now up; null until it did. */
const linkedId = writable<string | null>(null)

const savedAs = (id: string | null) => get(robots).find(robot => id !== null && robot.id === id)

/** Where the link last opened, which is another address than the chosen one while that one does not open. */
export const reachedAddress: Readable<string> = derived(
    [socket.reachedUrl, apiLocation],
    ([$reachedUrl, $location]) => ($reachedUrl ? new URL($reachedUrl).host : $location)
)

/** Links to the robot at an address, trying the others it is saved under in turn while that one does not open. */
export const connectRobot = (address = get(apiLocation)) => {
    if (address !== get(apiLocation)) apiLocation.set(address)
    const host = address || window.location.host
    wantedId = get(robots).find(robot => robot.addresses.includes(host))?.id ?? null
    socket.init(robotSocketUrl(address), () =>
        (savedAs(wantedId)?.addresses ?? []).filter(other => other !== host).map(robotSocketUrl)
    )
}

const moveTo = (id: string, address: string) => {
    const left = relocate(id, address, get(reachedAddress))
    if (left.includes(get(apiLocation))) apiLocation.set(address)
}

/**
 * Files the robot that answered under the address it was reached at. False when it is not the one the link was meant
 * for, as when the router gave its last IP to another: the link then goes on to that one's other addresses. Without
 * any, and on the page the answering robot itself serves, the robot that answered is taken instead.
 */
export const isRobotWanted = (identity: RobotIdentity) => {
    const { deviceId } = identity
    if (get(socket.transport) === 'websocket') {
        const reached = get(reachedAddress)
        const wanted = savedAs(wantedId)
        identify(reached, identity)
        const [next] = savedAs(wantedId)?.addresses ?? []
        const ownPage = get(apiLocation) === '' && reached === window.location.host
        if (wanted && deviceId && deviceId !== wantedId && next && !ownPage) {
            notifications.warning(
                `${reached} is another robot now, so ${wanted.name} was not reached there`,
                NOTICE_MS
            )
            connectRobot(get(apiLocation) === reached ? next : undefined)
            return false
        }
        wantedId = deviceId || null
    }
    linkedId.set(deviceId || null)
    if (deviceId && identity.hostname) moveTo(deviceId, localName(identity.hostname))
    return true
}

const localName = (hostname: string) => `${hostname.toLowerCase()}.local`

/** Keeps the linked robot's saved addresses true to the IP and the mDNS name it reports; returns what stops it. */
export const followSavedRobot = () => {
    const stops = [
        socket.onEvent('open', () => linkedId.set(null)),
        derived([linkedId, watch(WifiStatus)], values => values).subscribe(
            ([id, { value, stale }]) => {
                if (id && value?.localIp && !stale) moveTo(id, uint32ToIp(value.localIp))
            }
        ),
        derived([linkedId, watch(WifiSettings)], values => values).subscribe(
            ([id, { value, stale }]) => {
                if (id && value?.hostname && !stale) moveTo(id, localName(value.hostname))
            }
        )
    ]
    return () => stops.forEach(stop => stop())
}
