import { PUBLIC_EMBEDDED_BUILD } from '$env/static/public'

/** Set by `build:embedded`: the app the robot serves from its own flash. */
export const EMBEDDED_BUILD = PUBLIC_EMBEDDED_BUILD === 'true'

// Flash is scarce, so the robot-served app leaves out everything 3D: three.js, the models and the simulation.
export const HAS_3D_VIEW = !EMBEDDED_BUILD

/** The full app, 3D views included, on GitHub Pages (deploy.yml). */
export const HOSTED_APP_URL = 'https://runeharlyk.github.io/SpotMicroESP32-Leika/'
