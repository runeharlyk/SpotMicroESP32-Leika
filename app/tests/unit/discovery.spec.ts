// @vitest-environment-options { "url": "https://runeharlyk.github.io/SpotMicroESP32-Leika/" }
import type { AddressInfo } from 'net'
import { WebSocketServer } from 'ws'
import { describe, it, expect, afterEach, beforeEach, vi } from 'vitest'
import { deviceIdAt, probeAddress } from '../../src/lib/services/discovery'
import {
    CorrelationResponse,
    FeaturesDataResponse,
    Message
} from '../../src/lib/platform_shared/message'

// Stands in for a WebSocket that stays CONNECTING until the test opens it, which is how Chromium
// holds a connection to a local address while its local network access prompt is unanswered. Once
// open, the robot greets it with a pong, as the firmware greets every new socket.
class HeldWebSocket {
    static last: HeldWebSocket | undefined
    onopen: (() => void) | null = null
    onerror: (() => void) | null = null
    onclose: (() => void) | null = null
    onmessage: ((event: { data: unknown }) => void) | null = null
    binaryType = 'blob'
    constructor(readonly url: string) {
        HeldWebSocket.last = this
    }
    close() {}
    open() {
        this.onopen?.()
        const pong = Message.encode(Message.create({ pongmsg: {} })).finish()
        this.onmessage?.({ data: pong.slice().buffer })
    }
}

function fakeLocalNetworkPermission(state: PermissionState) {
    const status = Object.assign(new EventTarget(), { state })
    Object.defineProperty(navigator, 'permissions', {
        configurable: true,
        value: { query: vi.fn(async () => status) }
    })
    return {
        answer(next: PermissionState) {
            status.state = next
            status.dispatchEvent(new Event('change'))
        }
    }
}

describe('probeAddress', () => {
    beforeEach(() => {
        vi.useFakeTimers()
        vi.stubGlobal('WebSocket', HeldWebSocket)
    })

    afterEach(() => {
        vi.useRealTimers()
        vi.unstubAllGlobals()
        Reflect.deleteProperty(navigator, 'permissions')
    })

    it('waits for the local network prompt instead of timing out behind it', async () => {
        const permission = fakeLocalNetworkPermission('prompt')
        const settled = vi.fn()
        const probe = probeAddress('192.168.1.20', 1500).then(found => {
            settled(found)
            return found
        })

        await vi.advanceTimersByTimeAsync(10_000)
        expect(settled).not.toHaveBeenCalled()

        permission.answer('granted')
        await vi.advanceTimersByTimeAsync(0)
        HeldWebSocket.last!.open()

        await expect(probe).resolves.toBe(true)
    })

    it('still times out an unreachable address once access is granted', async () => {
        fakeLocalNetworkPermission('granted')
        const probe = probeAddress('192.168.1.20', 1500)

        await vi.advanceTimersByTimeAsync(1500)

        await expect(probe).resolves.toBe(false)
    })

    it('times out as before in browsers without the local network permission', async () => {
        const probe = probeAddress('192.168.1.20', 1500)

        await vi.advanceTimersByTimeAsync(1500)

        await expect(probe).resolves.toBe(false)
    })
})

describe('deviceIdAt', () => {
    it('reads which robot answers, past the greeting', async () => {
        const server = new WebSocketServer({ port: 0 })
        await new Promise(resolve => server.on('listening', resolve))
        server.on('connection', client => {
            client.send(Message.encode(Message.create({ pongmsg: {} })).finish())
            client.on('message', raw => {
                const request = Message.decode(new Uint8Array(raw as Buffer)).correlationRequest
                if (!request?.featuresDataRequest) return
                const correlationResponse = CorrelationResponse.create({
                    correlationId: request.correlationId,
                    statusCode: 200,
                    featuresDataResponse: FeaturesDataResponse.create({ deviceId: '240AC40BA1F3' })
                })
                client.send(Message.encode(Message.create({ correlationResponse })).finish())
            })
        })
        const { port } = server.address() as AddressInfo

        expect(await deviceIdAt(`localhost:${port}`, 2000)).toBe('240AC40BA1F3')

        await new Promise(resolve => server.close(resolve))
        expect(await deviceIdAt(`localhost:${port}`, 2000)).toBeNull()
    })
})
