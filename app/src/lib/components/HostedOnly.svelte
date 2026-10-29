<script lang="ts">
    import type { Snippet } from 'svelte'
    import { HOSTED_APP_URL } from '$lib/build-flags'

    interface Props {
        /** What is left out of the app the robot serves, as the subject of a sentence. */
        what: string
        children?: Snippet
    }

    const { what, children }: Props = $props()
</script>

<div
    class="flex h-full w-full flex-col items-center justify-center gap-1 p-4 text-center text-sm opacity-60"
    data-testid="hosted-only"
>
    <p>{what} is in the web app, not in the one built into the robot.</p>
    <p>
        Open it at
        <!-- eslint-disable-next-line svelte/no-navigation-without-resolve -- external URL -->
        <a class="link" href={HOSTED_APP_URL} target="_blank" rel="noreferrer"
            >runeharlyk.github.io</a
        > while online; the robot's access point has no internet.
    </p>
    {@render children?.()}
</div>
