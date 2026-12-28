import { afterEach, describe, expect, it, vi } from 'vitest'

const files = new Map<string, Uint8Array>()
vi.mock('../../src/lib/services/file-service', async () => {
    const { Result } = await import('../../src/lib/utilities')
    return { default: { getFile: async (key: string) => Result.ok(files.get(key)) } }
})

// The 3D models' meshes are unpacked from one zip into the browser's file cache, which fetch answers from.
describe('a mesh unpacked into the file cache', () => {
    const network = window.fetch
    afterEach(() => {
        window.fetch = network
        files.clear()
    })

    it('is found under a name with a space, which the browser asks for percent-encoded', async () => {
        window.fetch = vi.fn(async () => new Response(null, { status: 404 }))
        const { load } = await import('../../src/routes/+layout')
        await load()
        files.set('/URDF/lf shoulder.stl', new Uint8Array([1, 2, 3]))

        const response = await fetch(new Request('http://localhost/URDF/lf shoulder.stl'))
        expect([...new Uint8Array(await response.arrayBuffer())]).toEqual([1, 2, 3])
    })
})
