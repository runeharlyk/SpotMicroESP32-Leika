<script lang="ts">
    import { onDestroy } from 'svelte'
    import { HAS_3D_VIEW } from '$lib/build-flags'
    import HostedOnly from '$lib/components/HostedOnly.svelte'
    import { DownloadIcon, Play, UploadIcon } from '$lib/components/icons'
    import { legMode, type Editor } from '$lib/animation/editor'
    import { legTarget } from '$lib/animation/player'
    import { playClip, showPose, stopClip, uploadClip } from '$lib/animation/robot'
    import { createPoseStream } from '$lib/animation/pose-stream'
    import { ModesEnum, type AnimationEntry } from '$lib/platform_shared/message'
    import { mode } from '$lib/stores/model-store'
    import type { Variant } from '$lib/simulation/firmware/kin-config'
    import { saveFile } from '$lib/utilities/save-file'
    import Timeline from './Timeline.svelte'
    import PosePanel from './PosePanel.svelte'
    import ClipPanel from './ClipPanel.svelte'

    interface Props {
        editor: Editor
        variant: Variant
        /** The robot's clips, to refuse saving over a built-in; null when the robot has not answered. */
        clips: AnimationEntry[] | null
        onUploaded: () => void
        onNew: () => void
    }

    const { editor, variant, clips, onUploaded, onNew }: Props = $props()

    let working = $state(false)
    let problem = $state<string | null>(null)

    const current = $derived($editor)
    const playing = $derived(current.playing)
    const keyframe = $derived(current.document.keyframes[current.selected])
    // Joint legs are edited in the pose panel; a handle moves a foot.
    const handles = $derived(
        current.playing ?
            []
        :   [0, 1, 2, 3]
                .filter(leg => legMode(keyframe, leg) !== 'joints')
                .map(leg => ({ leg, offset: legTarget(keyframe, leg).v }))
    )
    const builtinName = $derived(
        clips?.some(c => c.builtin && c.name === current.document.name) ?? false
    )

    async function attempt(action: () => Promise<void>) {
        working = true
        problem = null
        try {
            await action()
        } catch (error) {
            problem = (error as Error).message
        } finally {
            working = false
        }
    }

    const save = async () => {
        if (builtinName)
            throw new Error(
                `${current.document.name} is built into the firmware; rename the clip to upload it`
            )
        await uploadClip(current.document)
        editor.markSaved()
        onUploaded()
    }

    const download = () =>
        saveFile(editor.toJson(), `${current.document.name}.json`, 'application/json')

    // Show on robot: the robot holds the pose the preview shows, from stand, until it is switched off, the robot leaves
    // the pose (a mode asked for elsewhere), or the robot refuses one.
    let stream = $state.raw<ReturnType<typeof createPoseStream> | undefined>()
    let held = false

    const endShowing = () => {
        stream?.close()
        stream = undefined
    }

    const startShowing = () => {
        problem = null
        held = false
        stream = createPoseStream(showPose, error => {
            stream = undefined
            problem = error.message
        })
    }

    const stopShowing = () => {
        endShowing()
        attempt(stopClip)
    }

    $effect(() => stream?.show(current.frame.pose))

    // Playback advances once an animation frame, with or without a preview to show it.
    $effect(() => {
        if (!playing) return
        let last = performance.now()
        let request = requestAnimationFrame(function advance(now) {
            editor.tick(Math.min(0.1, (now - last) / 1000))
            last = now
            request = requestAnimationFrame(advance)
        })
        return () => cancelAnimationFrame(request)
    })

    $effect(() => {
        if (!stream) return
        if ($mode.mode === ModesEnum.ANIMATE) held = true
        else if (held) endShowing()
    })

    onDestroy(() => {
        if (stream) stopClip().catch(() => {})
        endShowing()
    })

    const playOnRobot = () =>
        attempt(async () => {
            endShowing()
            if (current.dirty || !clips?.some(c => c.name === current.document.name)) await save()
            await playClip(
                current.document.name,
                Object.entries(current.values).map(([id, value]) => ({ id: Number(id), value }))
            )
        })
</script>

<div class="flex flex-col gap-4">
    <div class="flex flex-wrap items-center gap-2">
        <button class="btn btn-sm" onclick={onNew}>New clip</button>
        <button class="btn btn-sm" disabled={!!current.error} onclick={download}>
            <DownloadIcon class="mr-1 h-4 w-4" />Download JSON
        </button>
        <button
            class="btn btn-sm"
            disabled={working || !!current.error}
            onclick={() => attempt(save)}
        >
            <UploadIcon class="mr-1 h-4 w-4" />Save to robot
        </button>
        <button
            class="btn btn-sm btn-primary"
            disabled={working || !!current.error}
            onclick={playOnRobot}
        >
            <Play class="mr-1 h-4 w-4" />Play on robot
        </button>
        <button
            class="btn btn-sm"
            class:btn-active={!!stream}
            aria-pressed={!!stream}
            disabled={working || (!stream && !!current.error)}
            onclick={stream ? stopShowing : startShowing}
        >
            Show on robot
        </button>
        <span class="text-sm opacity-75" data-testid="document-state">
            {current.document.name}{current.dirty ? ', unsaved' : ''}
        </span>
    </div>

    {#if current.error}
        <div class="alert alert-warning" role="alert">{current.error}</div>
    {/if}
    {#if problem}
        <div class="alert alert-error" role="alert">{problem}</div>
    {/if}
    {#if current.frame.mask}
        <div class="alert alert-warning" role="alert">
            A foot is out of reach here; that leg stops at full stretch.
        </div>
    {/if}

    <div class="grid gap-4 lg:grid-cols-[3fr_2fr]">
        <div class="flex flex-col gap-3">
            {#if HAS_3D_VIEW}
                <div class="h-80 lg:h-[28rem]">
                    {#await import('$lib/components/AnimationPreview.svelte') then { default: AnimationPreview }}
                        <AnimationPreview
                            {variant}
                            frame={current.frame}
                            {handles}
                            onMove={(leg, offset) => editor.setLeg(leg, offset)}
                        />
                    {/await}
                </div>
            {:else}
                <div class="bg-base-200 rounded-xl">
                    <HostedOnly what="The 3D preview" />
                </div>
            {/if}
            <Timeline {editor} {current} />
        </div>
        <div class="flex flex-col gap-6">
            <PosePanel {editor} {current} />
            <ClipPanel {editor} {current} />
        </div>
    </div>
</div>
