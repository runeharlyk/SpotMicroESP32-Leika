/** The firmware's motion service as WebAssembly: esp32/test/host/motion_api.cpp, built by scripts/build_motion.js. */
export interface MotionModule {
    readonly HEAPF32: Float32Array
    readonly HEAP32: Int32Array
    readonly HEAPU8: Uint8Array
    UTF8ToString(address: number): string
    _malloc(bytes: number): number
    _free(address: number): void
    _motion_new(variant: number): number
    _motion_free(robot: number): void
    _motion_set_mode(robot: number, mode: number): void
    _motion_set_gait(robot: number, gait: number): void
    _motion_input(
        robot: number,
        lx: number,
        ly: number,
        rx: number,
        ry: number,
        height: number,
        speed: number,
        s1: number,
        holdHeading: number,
        climb: number
    ): void
    _motion_servo_speed(robot: number, limit: number): void
    /** The address of why the clip was refused, or 0. */
    _motion_play(
        robot: number,
        clip: number,
        size: number,
        ids: number,
        values: number,
        count: number
    ): number
    _motion_stop_clip(robot: number): void
    /** The address of its MotionSnapshot. */
    _motion_tick(
        robot: number,
        dt: number,
        roll: number,
        pitch: number,
        gyroX: number,
        gyroY: number,
        gyroZ: number
    ): number
}

export default function createMotion(): Promise<MotionModule>
