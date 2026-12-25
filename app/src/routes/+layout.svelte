<script lang="ts">
    import { onDestroy, onMount } from 'svelte'
    import { get } from 'svelte/store'
    import { page } from '$app/state'
    import { Modals, modals } from 'svelte-modals'
    import Toast from '$lib/components/toasts/Toast.svelte'
    import VariantSetup from '$lib/components/VariantSetup.svelte'
    import { notifications } from '$lib/components/toasts/notifications'
    import { fade } from 'svelte/transition'
    import '../app.css'
    import Menu from '../lib/components/menu/Menu.svelte'
    import Statusbar from '../lib/components/statusbar/statusbar.svelte'
    import {
        telemetry,
        mode,
        input,
        outControllerData,
        socket,
        apiLocation,
        canReachRobot,
        walkGait
    } from '$lib/stores'
    import { ControllerData, ModeData, RSSIData, WalkGaitData } from '$lib/platform_shared/message'
    import { Throttler } from '$lib/utilities'
    import { keepControlAlive, stopped } from '$lib/control-link'
    import { connectRobot, followSavedRobot } from '$lib/services/robot-link'
    import { mirrorRobot } from '$lib/robot-mirror'
    import { gaitState, modeState } from '$lib/robot/state'

    interface Props {
        children?: import('svelte').Snippet
    }

    let { children }: Props = $props()

    const inputThrottler = new Throttler()

    onMount(async () => {
        if (canReachRobot(page.url, $apiLocation)) connectRobot()

        addEventListeners()
        document.addEventListener('visibilitychange', handleVisibilityChange)

        outControllerData.subscribe(data =>
            inputThrottler.throttle(() => socket.emit(ControllerData, data), 100)
        )
        stopKeepAlive = keepControlAlive(
            () => get(outControllerData),
            data => socket.emit(ControllerData, data)
        )
        const modeMirror = mirrorRobot(
            mode,
            data => socket.emit(ModeData, data),
            (a, b) => a.mode === b.mode
        )
        const gaitMirror = mirrorRobot(
            walkGait,
            data => socket.emit(WalkGaitData, data),
            (a, b) => a.gait === b.gait
        )
        eventListeners.push(
            followSavedRobot(),
            modeMirror.stop,
            gaitMirror.stop,
            modeState.subscribe(({ value }) => value && modeMirror.report(value)),
            gaitState.subscribe(({ value }) => value && gaitMirror.report(value))
        )
    })

    let stopKeepAlive: (() => void) | undefined

    onDestroy(() => {
        stopKeepAlive?.()
        removeEventListeners()
        document.removeEventListener('visibilitychange', handleVisibilityChange)
    })

    const eventListeners: (() => void)[] = []
    const addEventListeners = () => {
        eventListeners.push(
            socket.onEvent('open', handleOpen),
            // A link ends in exactly one of these; the transport is detached at the first.
            socket.onEvent('close', handleClose),
            socket.onEvent('error', handleClose),
            socket.onEvent('unresponsive', handleClose),
            socket.onEvent('error', handleError),
            socket.on(RSSIData, data => telemetry.setRSSI(data))
        )
    }

    const removeEventListeners = () => {
        eventListeners.forEach(offFunction => offFunction())
    }

    const handleOpen = () => notifications.success('Connection to device established', 5000)

    const handleClose = () => {
        notifications.error('Connection to device lost', 5000)
        telemetry.setRSSI(RSSIData.create({ rssi: 0 }))
        input.update(stopped)
        outControllerData.update(stopped)
    }

    // A backgrounded tab stops driving the input store, so the robot would hold the last commanded
    // gait. Emit the neutral command directly: the throttled path defers into a timer the browser
    // also throttles, and drops the call outright if a send is already pending.
    const handleVisibilityChange = () => {
        if (!document.hidden) return
        input.update(stopped)
        const neutral = stopped(get(outControllerData))
        outControllerData.set(neutral)
        socket.emit(ControllerData, neutral)
    }

    const handleError = (data: unknown) => console.error(data)

    let menuOpen = $state(false)
</script>

<svelte:head>
    <title>{page.data.title}</title>
</svelte:head>

<div class="drawer">
    <input id="main-menu" type="checkbox" class="drawer-toggle" bind:checked={menuOpen} />
    <div class="drawer-content flex flex-col">
        <!-- Status bar content here -->
        <Statusbar />

        <!-- Main page content here -->
        {@render children?.()}
    </div>
    <!-- Side Navigation -->
    <div class="drawer-side z-30 shadow-lg">
        <label for="main-menu" class="drawer-overlay"></label>
        <Menu menuClicked={() => (menuOpen = false)} />
    </div>
</div>

<svelte:window onkeydown={e => e.key === 'Escape' && modals.closeAll()} />

<Modals>
    {#snippet backdrop()}
        <div
            class="fixed inset-0 z-40 max-h-full max-w-full bg-black/20 backdrop-blur-sm"
            transition:fade
            onclick={modals.closeAll}
            role="presentation"
        ></div>
    {/snippet}
</Modals>

<VariantSetup />

<Toast />
