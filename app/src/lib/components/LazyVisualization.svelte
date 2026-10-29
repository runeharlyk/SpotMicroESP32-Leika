<script lang="ts">
    import { HAS_3D_VIEW } from '$lib/build-flags'
    import HostedOnly from './HostedOnly.svelte'

    interface Props {
        defaultColor?: string | null
        orbit?: boolean
        ground?: boolean
    }

    const props: Props = $props()
</script>

{#if HAS_3D_VIEW}
    {#await import('./Visualization.svelte') then { default: Visualization }}
        <Visualization {...props} />
    {/await}
{:else}
    <HostedOnly what="The 3D view" />
{/if}
