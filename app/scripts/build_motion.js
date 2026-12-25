#!/usr/bin/env node
// Compiles the firmware's motion service (esp32/test/host/motion_api.cpp) to WebAssembly for the simulation, so the
// simulated robot runs the code the robot runs. Needs Emscripten: em++ from $EMSDK or on the PATH, or a pulled
// emscripten/emsdk Docker image; and Python for nanopb's headers. A build is kept until its inputs change.
//
// Without them the output is a module that rejects with the reason, or the build an earlier run made, so the rest of
// the app still builds. CI must have them, and fails without. `pnpm motion` runs this, and so do dev, build and the unit
// tests; build:embedded does not, as the robot's own app has no simulation.
import { execFileSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import {
    existsSync,
    mkdtempSync,
    readFileSync,
    readdirSync,
    renameSync,
    rmSync,
    writeFileSync
} from 'node:fs'
import path from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'

const EMSDK_IMAGE = 'emscripten/emsdk:7.0.5'
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..')
const outputDir = path.join(root, 'app', 'src', 'lib', 'simulation', 'firmware')
const output = path.join(outputDir, 'motion_wasm.mjs')
const stamp = path.join(outputDir, 'motion_wasm.hash')

const SOURCES = [
    'esp32/test/host/motion_api.cpp',
    'esp32/src/motion.cpp',
    'submodules/nanopb/pb_common.c',
    'submodules/nanopb/pb_decode.c',
    'esp32/src/platform_shared/animation.pb.c'
]
// The host tests' flags (esp32/test/host/test_host_programs.py), and one file that needs no fetch beside it.
const FLAGS = [
    '-std=gnu++20',
    '-O3',
    '-ffast-math',
    '-Wno-deprecated',
    '-DPB_ENABLE_MALLOC',
    '-Iesp32/test/host/stubs',
    '-Isubmodules/nanopb',
    '-idirafter',
    'esp32/include',
    '-idirafter',
    'esp32/src',
    '-sMODULARIZE',
    '-sEXPORT_ES6',
    '-sENVIRONMENT=web',
    '-sSINGLE_FILE',
    '-sSINGLE_FILE_BINARY_ENCODE=0',
    '-sALLOW_MEMORY_GROWTH',
    '-sEXPORTED_FUNCTIONS=_malloc,_free',
    '-sEXPORTED_RUNTIME_METHODS=HEAPF32,HEAP32,HEAPU8,UTF8ToString'
]

const filesUnder = (folder, extensions) =>
    readdirSync(path.join(root, folder), { recursive: true, withFileTypes: true })
        .filter(entry => entry.isFile() && extensions.includes(path.extname(entry.name)))
        .map(entry => path.relative(root, path.join(entry.parentPath, entry.name)))
        // Generated: the protocol's code, from the schemas hashed beside it, and the app a firmware build embeds.
        .filter(file => !file.includes('.pb.') && path.basename(file) !== 'WWWData.h')

function hashInputs() {
    const files = [
        ...SOURCES.filter(file => !file.includes('.pb.')),
        ...filesUnder('esp32/include', ['.h', '.hpp']),
        ...filesUnder('esp32/test/host/stubs', ['.h']),
        ...filesUnder('platform_shared', ['.proto', '.options']),
        ...['pb.h', 'pb_common.h', 'pb_decode.h'].map(name => `submodules/nanopb/${name}`)
    ]
    const hash = createHash('sha256').update(FLAGS.join(' '))
    for (const file of files.map(name => name.replaceAll('\\', '/')).sort()) {
        // As git stores them: a checkout may hold either line ending.
        const text = readFileSync(path.join(root, file), 'utf8').replaceAll('\r\n', '\n')
        hash.update(file).update(text)
    }
    return hash.digest('hex')
}

const runs = (command, args) => {
    try {
        execFileSync(command, args, { stdio: 'ignore' })
        return true
    } catch {
        return false
    }
}

/** How to run em++ from the repository's root, or null. */
function findCompiler() {
    const windows = process.platform === 'win32'
    const inSdk = process.env.EMSDK && path.join(process.env.EMSDK, 'upstream', 'emscripten')
    for (const folder of ['', ...(inSdk ? [inSdk] : [])]) {
        const name = path.join(folder, 'em++')
        const [command, first] = windows ? ['cmd', ['/c', `${name}.bat`]] : [name, []]
        if (runs(command, [...first, '--version']))
            return args =>
                execFileSync(command, [...first, ...args], { cwd: root, stdio: 'inherit' })
    }
    if (!runs('docker', ['image', 'inspect', EMSDK_IMAGE])) return null
    const user = windows ? [] : ['--user', `${process.getuid()}:${process.getgid()}`]
    const container = ['run', '--rm', ...user, '-v', `${root}:/src`, '-w', '/src', EMSDK_IMAGE]
    return args => execFileSync('docker', [...container, 'em++', ...args], { stdio: 'inherit' })
}

function generateHeaders() {
    const script = 'esp32/scripts/compile_protos.py'
    const packages = ['--with', 'protobuf', '--with', 'grpcio-tools']
    const [command, ...args] =
        runs('uv', ['--version']) ? ['uv', 'run', '--no-project', ...packages, 'python', script]
        : runs('python3', ['--version']) ? ['python3', script]
        : ['python', script]
    execFileSync(command, args, {
        cwd: root,
        env: { ...process.env, PYTHONUTF8: '1' },
        stdio: ['ignore', 'ignore', 'inherit']
    })
}

function unbuilt(reason) {
    if (process.env.CI) throw new Error(`The firmware's motion code was not built: ${reason}`)
    if (existsSync(stamp)) {
        console.warn(
            `Keeping the simulation's earlier motion code, older than the firmware's: ${reason}`
        )
        return
    }
    const message = `The simulation's motion code was not built: ${reason}. Then run pnpm motion.`
    console.warn(message)
    writeFileSync(
        output,
        `export default () => Promise.reject(new Error(${JSON.stringify(message)}))\n`
    )
}

export function buildMotion() {
    const inputs = hashInputs()
    if (existsSync(output) && existsSync(stamp) && readFileSync(stamp, 'utf8') === inputs) return
    const compile = findCompiler()
    if (!compile)
        return unbuilt(`install Emscripten, or pull its Docker image (docker pull ${EMSDK_IMAGE})`)
    generateHeaders()
    const folder = mkdtempSync(path.join(outputDir, '.motion-'))
    try {
        const built = path.join(folder, 'motion_wasm.mjs')
        const relative = path.relative(root, built).replaceAll('\\', '/')
        compile([...FLAGS, ...SOURCES, '-o', relative])
        rmSync(stamp, { force: true })
        renameSync(built, output)
        writeFileSync(stamp, inputs)
    } finally {
        rmSync(folder, { recursive: true, force: true })
    }
    console.log(`The firmware's motion code was built: ${path.relative(root, output)}`)
}

/** Vitest's global setup: the unit tests run the firmware as it is now. */
export default buildMotion

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) buildMotion()
