<script lang="ts">
    import { GaitParameters, GaitSettings } from '$lib/platform_shared/api'
    import { WalkGaits } from '$lib/platform_shared/message'
    import { robotRequest } from '$lib/robot-request'
    import { SettingsForm } from '$lib/robot/settings.svelte'
    import { drivenGait, drivesSimulation, simulation } from '$lib/stores/drive'

    type Gait = 'trot' | 'crawl'
    type Field = keyof GaitParameters

    // The ranges the robot admits (settings/gait_settings.h); a field written as 0 walks the variant's default.
    const FIELDS: {
        field: Field
        label: string
        meaning: string
        unit: string
        step: number
        range: Record<Gait, [min: number, max: number]>
    }[] = [
        {
            field: 'stride',
            label: 'Stride',
            meaning: "The share of the robot's longest step a full stick strokes",
            unit: '',
            step: 0.01,
            range: { trot: [0.2, 1], crawl: [0.2, 1] }
        },
        {
            field: 'standRatio',
            label: 'Stand ratio',
            meaning: 'The share of the cycle a foot stands',
            unit: '',
            step: 0.01,
            range: { trot: [0.5, 0.9], crawl: [0.8, 0.95] }
        },
        {
            field: 'cadence',
            label: 'Cadence',
            meaning: 'Cycles per second at a full speed slider',
            unit: '/s',
            step: 0.05,
            range: { trot: [0.25, 6], crawl: [0.25, 6] }
        }
    ]
    const GAIT_NAMES: Record<Gait, string> = { trot: 'Trot', crawl: 'Crawl' }

    // AUTO walks the crawl for a short stick and the trot for a long one, each by its own settings.
    const gaits: Gait[] = $derived(
        $drivenGait === WalkGaits.TROT ? ['trot']
        : $drivenGait === WalkGaits.CRAWL ? ['crawl']
        : ['trot', 'crawl']
    )

    // The simulation's own settings, never stored, and the defaults of the robot it runs, which they hold 0 for.
    const { gaitSettings: simulated, gaitDefaults } = simulation

    // The robot's settings as it stores them, followed while the controls drive it; a dragged slider is in the draft
    // until it is let go and written. The draft holds what the robot stores, its floats, so the push matches it.
    const robot = new SettingsForm(GaitSettings, stored => stored)
    $effect(() => {
        if (!$drivesSimulation) return robot.follow()
    })
    let refusal = $state<string | null>(null)

    // A robot whose firmware has no gait settings, or has not said yet, shows none.
    const shown = $derived(
        $drivesSimulation ?
            $gaitDefaults !== null
        :   robot.watched.value !== undefined && robot.draft !== null
    )

    // As the robot reports them: what each gait walks, its default where nothing is set.
    const valueOf = (gait: Gait, field: Field) =>
        $drivesSimulation ?
            $simulated[gait]?.[field] || ($gaitDefaults?.[gait]?.[field] ?? 0)
        :   (robot.draft?.[gait]?.[field] ?? 0)

    const setSimulated = (gait: Gait, field: Field, value: number) =>
        simulated.update(settings => ({
            ...settings,
            [gait]: { ...(settings[gait] ?? GaitParameters.create()), [field]: value }
        }))

    const drafted = (gait: Gait) => $state.snapshot(robot.draft?.[gait]) ?? GaitParameters.create()

    // Only the gait written is sent; the robot keeps the other as stored.
    const write = async (gait: Gait, parameters: GaitParameters) => {
        refusal = null
        try {
            await robot.save(() =>
                robotRequest({ gaitSettings: GaitSettings.create({ [gait]: parameters }) })
            )
        } catch (error) {
            refusal = (error as Error).message
            robot.reset()
        }
    }

    const slide = (gait: Gait, field: Field, value: number) => {
        if ($drivesSimulation) return setSimulated(gait, field, value)
        const parameters = robot.draft?.[gait]
        if (parameters) parameters[field] = Math.fround(value)
    }

    const letGo = (gait: Gait) => {
        if (!$drivesSimulation) void write(gait, drafted(gait))
    }

    const toDefault = (gait: Gait, field: Field) => {
        if ($drivesSimulation) setSimulated(gait, field, 0)
        else void write(gait, { ...drafted(gait), [field]: 0 })
    }
</script>

{#if shown}
    <div class="mt-3 flex flex-col gap-2">
        {#each gaits as gait (gait)}
            <fieldset class="min-w-0">
                <legend class="text-xs font-semibold opacity-70">{GAIT_NAMES[gait]}</legend>
                <div class="grid grid-cols-3 gap-3">
                    {#each FIELDS as { field, label, meaning, unit, step, range } (field)}
                        {@const id = `gait-${gait}-${field}`}
                        {@const value = valueOf(gait, field)}
                        {@const name = `${GAIT_NAMES[gait]} ${label.toLowerCase()}`}
                        <div class="min-w-0">
                            <div class="flex items-baseline justify-between gap-1">
                                <label
                                    for={id}
                                    title={meaning}
                                    class="truncate text-xs font-medium opacity-70"
                                >
                                    {label}
                                </label>
                                <span
                                    class="font-mono text-xs tabular-nums opacity-70"
                                    data-testid="{id}-value"
                                >
                                    {value ? `${value.toFixed(2)}${unit}` : 'default'}
                                </span>
                            </div>
                            <input
                                type="range"
                                {id}
                                aria-label={name}
                                min={range[gait][0]}
                                max={range[gait][1]}
                                {step}
                                {value}
                                oninput={event =>
                                    slide(gait, field, Number(event.currentTarget.value))}
                                onchange={() => letGo(gait)}
                                class="range range-xs pointer-coarse:range-sm range-secondary w-full"
                            />
                            <button
                                type="button"
                                class="btn btn-ghost btn-xs pointer-coarse:btn-sm px-1 font-normal opacity-70"
                                aria-label="Default {name.toLowerCase()}"
                                onclick={() => toDefault(gait, field)}
                            >
                                Default
                            </button>
                        </div>
                    {/each}
                </div>
            </fieldset>
        {/each}
        {#if !$drivesSimulation && refusal}
            <p role="alert" class="text-error text-xs">Not taken: {refusal}</p>
        {/if}
        {#if !$drivesSimulation && robot.changedOnRobot}
            <p class="text-warning text-xs" data-testid="changed-on-robot">
                Changed on the robot meanwhile.
                <button class="link" type="button" onclick={() => robot.reset()}>
                    Show the robot's
                </button>
            </p>
        {/if}
    </div>
{/if}
