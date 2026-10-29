<script lang="ts">
    import { HAS_3D_VIEW } from '$lib/build-flags'
    import HostedOnly from './HostedOnly.svelte'
</script>

{#if HAS_3D_VIEW}
    {#await import('./SimulationView.svelte') then { default: SimulationView }}
        <SimulationView />
    {/await}
{:else}
    <HostedOnly what="The simulation">
        <p>Here the controls drive the robot.</p>
    </HostedOnly>
{/if}
