import { readFileSync } from 'fs'
import { resolve } from 'path'
import { describe, expect, it } from 'vitest'

const app = resolve(__dirname, '../..')
const pngSize = (file: string) => {
    const bytes = readFileSync(resolve(app, 'static', file))
    return `${bytes.readUInt32BE(16)}x${bytes.readUInt32BE(20)}`
}

// What Chromium asks of an app it offers to install: https://web.dev/articles/install-criteria
describe('the web app manifest', () => {
    const [, href] =
        readFileSync(resolve(app, 'src/app.html'), 'utf8').match(
            /<link rel="manifest" href="%sveltekit\.assets%\/([^"]+)"/
        ) ?? []

    it('is linked from the page and makes the app installable at the path it is served from', () => {
        const manifest = JSON.parse(readFileSync(resolve(app, 'static', href), 'utf8'))

        expect(manifest.name).toBeTruthy()
        expect(manifest.display).toBe('standalone')
        const served = 'https://robots.test/leika/'
        expect(new URL(manifest.start_url, served + href).href).toBe(served)
        expect(new URL(manifest.scope, served + href).href).toBe(served)
        const icons: { src: string; sizes: string }[] = manifest.icons
        expect(icons.map(icon => icon.sizes)).toEqual(['192x192', '512x512'])
        for (const icon of icons) expect(pngSize(icon.src)).toBe(icon.sizes)
    })
})
