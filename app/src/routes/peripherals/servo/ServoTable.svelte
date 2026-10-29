<script lang="ts">
    import { robotRequest } from '$lib/robot-request'
    import { ServoSettings } from '$lib/platform_shared/api'
    import { notifications } from '$lib/components/toasts/notifications'
    import Spinner from '$lib/components/Spinner.svelte'
    import { Warning } from '$lib/components/icons'
    import { SettingsForm } from '$lib/robot/settings.svelte'
    import {
        JOINT_NAMES,
        LEG_NAMES,
        channelsProblem,
        jointChannel,
        servoJoint
    } from '$lib/calibration/leg-pose'
    import LegDiagram from './LegDiagram.svelte'
    import { HAS_3D_VIEW } from '$lib/build-flags'
    import HostedOnly from '$lib/components/HostedOnly.svelte'
    import { servoSpeedLimit, servoSupplyVolts, walkJointSpeedCap } from '$lib/servo-speed'
    import { connectionFeatures } from '$lib/stores/featureFlags'

    interface Props {
        servoSettings?: ServoSettings | null
        jointId?: number
        pwm?: number
    }

    let { servoSettings = $bindable(null), jointId = 0, pwm = 306 }: Props = $props()

    // The map as edited here; a robot without a stored map shows joint j on channel j, and keeps it until one is edited.
    let channels: number[] = $state([])
    let channelsEdited = $state(false)
    const channelError = $derived(channelsEdited ? channelsProblem(channels) : null)

    // The stored settings as the robot pushes them, and every client's calibration with them; the table edits a copy.
    const form = new SettingsForm(ServoSettings, stored => stored)
    $effect(() => form.follow())
    $effect(() => {
        const draft = form.draft
        servoSettings = draft
        if (draft && !channelsEdited)
            channels = draft.servos.map((_, joint) => jointChannel(draft, joint))
    })

    const syncConfig = async () => {
        if (!servoSettings || channelError) return
        const saved: ServoSettings = {
            servos: servoSettings.servos,
            channels: channelsEdited ? [...channels] : servoSettings.channels,
            model: undefined,
            supplyVoltage: servoSettings.supplyVoltage
        }
        notifications.info('Uploading servo config...', 3000)
        try {
            await form.save(() => robotRequest({ servoSettings: saved }))
            channelsEdited = false
            notifications.success('Servo config uploaded successfully', 3000)
        } catch (error) {
            notifications.error(`Servo config upload failed: ${(error as Error).message}`, 5000)
        }
    }

    const setCenterPWM = async () => {
        if (!servoSettings || jointId === -1) return
        servoSettings.servos[jointId].centerPwm = pwm
        await syncConfig()
    }

    const editChannel = (joint: number, value: number) => {
        channels[joint] = value
        channelsEdited = true
    }

    // Only a supply above 0 is sent: 0 tells the robot to keep the one it has.
    const editSupply = (volts: number) => {
        if (servoSettings && volts > 0) servoSettings.supplyVoltage = volts
    }

    const jointName = (joint: number) => {
        const { leg, joint: part } = servoJoint(joint)
        return `${LEG_NAMES[leg]} ${JOINT_NAMES[part].toLowerCase()}`
    }
</script>

<div>
    <button class="btn btn-sm btn-primary" onclick={() => setCenterPWM()} disabled={jointId === -1}>
        Set centre PWM
    </button>
</div>

{#if !servoSettings && form.problem}
    <div role="alert" class="alert alert-error alert-soft">
        <Warning class="h-6 w-6 shrink-0" />
        <span>{form.problem}</span>
    </div>
{:else if !servoSettings}
    <Spinner />
{/if}

{#if servoSettings}
    {#if servoSettings.model}
        {@const centers = servoSettings.servos.map(servo => servo.centerPwm)}
        <LegDiagram model={servoSettings.model} {centers} {jointId} {pwm} />
        {#if HAS_3D_VIEW}
            {#await import('./CalibrationModel.svelte') then { default: CalibrationModel }}
                <CalibrationModel model={servoSettings.model} {centers} {jointId} {pwm} />
            {/await}
        {:else}
            <div class="bg-base-200 rounded-xl">
                <HostedOnly what="The 3D model" />
            </div>
        {/if}
    {:else}
        <div role="alert" class="alert alert-warning alert-soft">
            {#if $connectionFeatures?.variant === ''}
                The joint model depends on which robot this is; choose its variant to calibrate
                here.
            {:else}
                This robot's firmware predates the joint model; update it to calibrate here.
            {/if}
        </div>
    {/if}
    {@const servoLimit = servoSpeedLimit(servoSupplyVolts(servoSettings))}
    <div class="flex flex-wrap items-center gap-2">
        <label class="flex items-center gap-2">
            Servo supply
            <input
                type="number"
                class="input input-sm input-bordered w-20"
                value={servoSupplyVolts(servoSettings)}
                onblur={syncConfig}
                oninput={event => editSupply(Number((event.target as HTMLInputElement).value))}
                min="4"
                max="8.4"
                step="0.1"
            />
            V
        </label>
        <span class="text-sm opacity-70" data-testid="servo-speeds">
            Servos turn up to {Math.round(servoLimit)} deg/s, the walk up to {Math.round(
                walkJointSpeedCap(servoLimit)
            )} deg/s (MG92B rated 4.8 to 6 V, held at the nearer rating outside)
        </span>
    </div>
    {#if channelError}
        <div role="alert" class="alert alert-error alert-soft">{channelError}; not saved.</div>
    {/if}
    <div class="overflow-x-auto">
        <table class="table table-xs">
            <thead>
                <tr>
                    <th>Joint</th>
                    <th>Channel</th>
                    <th>Centre PWM</th>
                </tr>
            </thead>
            <tbody>
                {#each servoSettings.servos as servo, joint (joint)}
                    <tr class="hover:bg-base-200 {joint === jointId ? 'bg-base-200' : ''}">
                        <td class="font-medium">{jointName(joint)}</td>
                        <td>
                            <input
                                type="number"
                                class="input input-sm input-bordered w-16"
                                value={channels[joint]}
                                onblur={syncConfig}
                                oninput={event =>
                                    editChannel(
                                        joint,
                                        Number((event.target as HTMLInputElement).value)
                                    )}
                                min="0"
                                max="15"
                            />
                        </td>
                        <td>
                            <input
                                type="number"
                                class="input input-sm input-bordered w-20"
                                value={servo.centerPwm}
                                onblur={syncConfig}
                                oninput={event =>
                                    (servo.centerPwm = Number(
                                        (event.target as HTMLInputElement).value
                                    ))}
                                min="125"
                                max="600"
                            />
                        </td>
                    </tr>
                {/each}
            </tbody>
        </table>
    </div>
{/if}
