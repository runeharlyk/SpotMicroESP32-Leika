/// <reference no-default-lib="true"/>
/// <reference lib="esnext" />
/// <reference lib="webworker" />
/// <reference types="@sveltejs/kit" />

import { base, build, files, version } from '$service-worker'

const worker = self as unknown as ServiceWorkerGlobalScope

// The hosted app shares its origin with other pages, whose caches are not this worker's to delete.
const CACHE_PREFIX = 'leika-'
const CACHE = `${CACHE_PREFIX}${version}`
const SHELL = `${base}/`
const FLASHER = `${base}/flash/`
const NAVIGATION_TIMEOUT_MS = 3000

// The physics engine and the robot models, some 17 MB, are kept once a page used them.
const LARGE = /\.(wasm|zip|stl|urdf|xacro|xml)$/i
const ASSETS = new Set([...build, ...files])
const PRECACHED = [...ASSETS].filter(path => !LARGE.test(path))

// No worker takes over from the one before while a page is open: that page still loads its version's code from it.
worker.addEventListener('install', event => {
    // Past the browser's HTTP cache, which may hold the last version's page.
    const requests = [...PRECACHED, SHELL].map(path => new Request(path, { cache: 'reload' }))
    event.waitUntil(caches.open(CACHE).then(cache => cache.addAll(requests)))
})

const deleteOldVersions = async () => {
    const old = (await caches.keys()).filter(
        name => name.startsWith(CACHE_PREFIX) && name !== CACHE
    )
    await Promise.all(old.map(name => caches.delete(name)))
}

worker.addEventListener('activate', event => {
    event.waitUntil(deleteOldVersions().then(() => worker.clients.claim()))
})

const openAsset = async (request: Request) => {
    const cache = await caches.open(CACHE)
    const cached = await cache.match(request)
    if (cached) return cached
    const response = await fetch(request)
    if (response.ok) await cache.put(request, response.clone())
    return response
}

// A phone on the robot's access point has a network without the internet, where a request may hang.
const openPage = async (request: Request) => {
    const timeout = new Promise<never>((_, reject) =>
        setTimeout(() => reject(new Error('The page did not load in time')), NAVIGATION_TIMEOUT_MS)
    )
    try {
        return await Promise.race([fetch(request), timeout])
    } catch {
        const cache = await caches.open(CACHE)
        return (await cache.match(SHELL)) ?? Response.error()
    }
}

worker.addEventListener('fetch', event => {
    const { request } = event
    const { origin, pathname } = new URL(request.url)
    if (request.method !== 'GET' || origin !== worker.location.origin) return

    if (ASSETS.has(pathname)) event.respondWith(openAsset(request))
    else if (
        request.mode === 'navigate' &&
        pathname.startsWith(SHELL) &&
        !pathname.startsWith(FLASHER)
    )
        event.respondWith(openPage(request))
})
