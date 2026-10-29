import type { Plugin } from 'vite'

/** The 3D code the robot-served app leaves out: three.js and what loads models into it, and the views built on it. */
const THREE_D_MODULES = [
    /\/node_modules\/(\.pnpm\/[^/]+\/node_modules\/)?(three|urdf-loader|xacro-parser|expr-eval-fork|@mujoco\/mujoco)\//,
    /\/src\/lib\/(sceneBuilder\.ts|utilities\/model-utilities\.ts|simulation\/(load|robot-sim)\.ts)$/,
    /\/src\/lib\/components\/(Visualization|SimulationView|AnimationPreview)\.svelte$/,
    /\/src\/routes\/peripherals\/servo\/CalibrationModel\.svelte$/
]

/** The modules of a client bundle that are 3D code and still have code in the output. */
const threeDModulesIn = (modules: Record<string, { renderedLength: number }>) =>
    Object.entries(modules)
        .filter(([, { renderedLength }]) => renderedLength > 0)
        .map(([id]) => id.replaceAll('\\', '/'))
        .filter(id => THREE_D_MODULES.some(pattern => pattern.test(id)))

/** Fails the robot-served app's build if any 3D code reaches its bundle, which the firmware's flash has no room for. */
export default function noThreeD(): Plugin {
    let ssr = false
    return {
        name: 'vite-plugin-no-3d',
        apply: 'build',
        configResolved(config) {
            ssr = !!config.build.ssr
        },
        generateBundle(_, bundle) {
            if (ssr) return
            const found = Object.values(bundle).flatMap(output =>
                output.type === 'chunk' ? threeDModulesIn(output.modules) : []
            )
            if (found.length)
                this.error(
                    `The embedded build contains 3D code:\n${[...new Set(found)].join('\n')}`
                )
        }
    }
}
