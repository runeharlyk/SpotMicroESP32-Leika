import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'

const ORIGIN = 'https://robots.test'
const at = (path: string) => new URL(path, ORIGIN).href
const urlOf = (request: string | Request) => at(typeof request === 'string' ? request : request.url)

type Site = Map<string, string>

class FakeCache {
    readonly entries = new Map<string, Response>()
    async match(request: string | Request) {
        return this.entries.get(urlOf(request))?.clone()
    }
    async put(request: string | Request, response: Response) {
        this.entries.set(urlOf(request), response)
    }
    async addAll(requests: (string | Request)[]) {
        for (const request of requests) {
            const response = await fetch(request)
            if (!response.ok) throw new TypeError(`${urlOf(request)} did not load`)
            await this.put(request, response)
        }
    }
}

// A browser around the worker: its caches, its events and a network that serves `site` until it is cut.
class Browser {
    readonly stores = new Map<string, FakeCache>()
    readonly requested: string[] = []
    private readonly listeners = new Map<string, (event: unknown) => void>()
    private network: 'up' | 'down' | 'hanging' = 'up'

    constructor(private readonly site: Site) {
        vi.stubGlobal('caches', {
            open: async (name: string) => {
                if (!this.stores.has(name)) this.stores.set(name, new FakeCache())
                return this.stores.get(name)
            },
            keys: async () => [...this.stores.keys()],
            delete: async (name: string) => this.stores.delete(name)
        })
        vi.stubGlobal('Request', PageRequest)
        vi.stubGlobal('fetch', async (request: string | Request) => {
            this.requested.push(new URL(urlOf(request)).pathname)
            if (this.network === 'hanging') return new Promise(() => {})
            if (this.network === 'down') throw new TypeError('Failed to fetch')
            const body = this.site.get(new URL(urlOf(request)).pathname)
            return new Response(body ?? 'missing', { status: body === undefined ? 404 : 200 })
        })
        vi.stubGlobal('self', {
            location: new URL(ORIGIN),
            clients: { claim: async () => {} },
            addEventListener: (type: string, listener: (event: unknown) => void) =>
                this.listeners.set(type, listener)
        })
    }

    async load() {
        vi.resetModules()
        await import('../../src/service-worker')
        await this.lifecycle('install')
        await this.lifecycle('activate')
        this.requested.length = 0
    }

    cut(network: 'down' | 'hanging' = 'down') {
        this.network = network
    }

    cached(name: string) {
        return [...(this.stores.get(name)?.entries.keys() ?? [])].map(url => new URL(url).pathname)
    }

    /** What the worker answers a request of a page with; null when it leaves it to the browser. */
    async request(url: string, mode = 'no-cors', method = 'GET'): Promise<string | null> {
        let answer: Promise<Response> | null = null
        const work: Promise<unknown>[] = []
        this.listeners.get('fetch')!({
            request: { url: at(url), mode, method },
            respondWith: (response: Promise<Response>) => (answer = response),
            waitUntil: (promise: Promise<unknown>) => work.push(promise)
        })
        const response = answer === null ? null : await (answer as Promise<Response>)
        await Promise.all(work)
        return response && response.text()
    }

    private async lifecycle(type: string) {
        const work: Promise<unknown>[] = []
        this.listeners.get(type)!({ waitUntil: (promise: Promise<unknown>) => work.push(promise) })
        await Promise.all(work)
    }
}

class PageRequest {
    readonly url: string
    constructor(
        url: string,
        readonly init?: RequestInit
    ) {
        this.url = at(url)
    }
}

const site = (): Site =>
    new Map([
        ['/leika/', 'shell'],
        ['/leika/controller', 'controller page'],
        ['/leika/_app/immutable/entry/app.js', 'code'],
        ['/leika/_app/immutable/assets/0.css', 'style'],
        ['/leika/_app/immutable/assets/mujoco.wasm', 'physics'],
        ['/leika/logo192.png', 'logo'],
        ['/leika/manifest.json', 'manifest'],
        ['/leika/spot_pico.zip', 'model']
    ])

describe('the hosted app offline', () => {
    let browser: Browser

    beforeEach(async () => {
        browser = new Browser(site())
        browser.stores.set('leika-1', new FakeCache())
        browser.stores.set('shell-7', new FakeCache())
        await browser.load()
    })

    afterEach(() => {
        vi.useRealTimers()
        vi.unstubAllGlobals()
    })

    it("holds the app after the first visit, in place of the last version's", () => {
        expect(browser.cached('leika-2').sort()).toEqual([
            '/leika/',
            '/leika/_app/immutable/assets/0.css',
            '/leika/_app/immutable/entry/app.js',
            '/leika/logo192.png',
            '/leika/manifest.json'
        ])
        expect([...browser.stores.keys()].sort()).toEqual(['leika-2', 'shell-7'])
    })

    it('opens any page of the app without a network', async () => {
        expect(await browser.request('/leika/controller', 'navigate')).toBe('controller page')
        browser.cut()
        expect(await browser.request('/leika/controller', 'navigate')).toBe('shell')
        expect(await browser.request('/leika/_app/immutable/entry/app.js')).toBe('code')
    })

    it('opens the app on a network that never answers, as a phone on the robot has', async () => {
        vi.useFakeTimers()
        browser.cut('hanging')
        const opened = browser.request('/leika/controller', 'navigate')
        await vi.advanceTimersByTimeAsync(3000)
        expect(await opened).toBe('shell')
    })

    it('keeps the physics and the models once they were used', async () => {
        expect(await browser.request('/leika/spot_pico.zip')).toBe('model')
        browser.cut()
        expect(await browser.request('/leika/spot_pico.zip')).toBe('model')
        await expect(browser.request('/leika/_app/immutable/assets/mujoco.wasm')).rejects.toThrow(
            'Failed to fetch'
        )
    })

    it('does not keep a failed answer', async () => {
        browser = new Browser(new Map([...site()].filter(([path]) => !path.endsWith('.zip'))))
        await browser.load()
        expect(await browser.request('/leika/spot_pico.zip')).toBe('missing')
        expect(browser.cached('leika-2')).not.toContain('/leika/spot_pico.zip')
    })

    it('leaves the robot, the web flasher and writes to the network', async () => {
        for (const url of [
            '/api/camera/stream',
            '/leika/api/camera/stream',
            'http://192.168.1.40/api/camera/stream'
        ])
            expect(await browser.request(url)).toBeNull()
        expect(await browser.request('/leika/flash/', 'navigate')).toBeNull()
        expect(await browser.request('/leika/flash/firmware/leika.bin')).toBeNull()
        expect(await browser.request('/leika/', 'navigate', 'POST')).toBeNull()
    })
})
