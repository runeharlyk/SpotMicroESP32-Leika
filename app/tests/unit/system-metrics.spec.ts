import { describe, it, expect, afterEach, vi } from 'vitest'
import { flushSync, mount, unmount } from 'svelte'
import SystemMetrics from '../../src/routes/system/metrics/SystemMetrics.svelte'
import { analytics } from '../../src/lib/stores/analytics'
import { AnalyticsData } from '../../src/lib/platform_shared/message'

describe('SystemMetrics', () => {
    afterEach(() => vi.useRealTimers())

    it('stops refreshing its charts once it is unmounted', () => {
        vi.useFakeTimers()
        const component = mount(SystemMetrics, { target: document.body })
        flushSync()
        const timersWhileMounted = vi.getTimerCount()

        unmount(component)

        expect(timersWhileMounted).toBeGreaterThan(0)
        expect(vi.getTimerCount()).toBe(0)
    })

    it('lists each task with the least stack it had to spare, as the robot reported it', () => {
        analytics.addData(
            AnalyticsData.create({
                taskStacks: [
                    { name: 'Control task', stackFreeMin: 912 },
                    { name: 'Serial link', stackFreeMin: 5800 }
                ]
            })
        )
        const component = mount(SystemMetrics, { target: document.body })
        flushSync()

        const rows = [...document.body.querySelectorAll('tr')].map(row =>
            [...row.querySelectorAll('td')].map(cell => cell.textContent?.trim())
        )
        expect(rows).toContainEqual(['Control task', '912 B'])
        expect(rows).toContainEqual(['Serial link', '5800 B'])
        unmount(component)
    })

    const lateTicks = () =>
        document.body.querySelector('[data-testid="late-ticks"]')?.textContent?.trim()

    it('shows the late control ticks of the last two seconds beside those since the robot started', () => {
        analytics.addData(AnalyticsData.create({ controlTicks: 1000, controlTicksLate: 7 }))
        const component = mount(SystemMetrics, { target: document.body })
        flushSync()
        expect(lateTicks()).toBe('Late control ticks: 7 of 1000 since start')

        analytics.addData(AnalyticsData.create({ controlTicks: 1200, controlTicksLate: 10 }))
        flushSync()
        expect(lateTicks()).toBe('Late control ticks: 3 of the last 200, 10 of 1200 since start')
        unmount(component)
    })

    it('starts the window afresh when the robot restarted between two reports', () => {
        analytics.addData(AnalyticsData.create({ controlTicks: 90000, controlTicksLate: 40 }))
        analytics.addData(AnalyticsData.create({ controlTicks: 150, controlTicksLate: 1 }))
        const component = mount(SystemMetrics, { target: document.body })
        flushSync()
        expect(lateTicks()).toBe('Late control ticks: 1 of 150 since start')
        unmount(component)
    })

    it('says nothing of late ticks for firmware that does not count them', () => {
        analytics.addData(AnalyticsData.create({ uptime: 5 }))
        const component = mount(SystemMetrics, { target: document.body })
        flushSync()
        expect(lateTicks()).toBeUndefined()
        unmount(component)
    })
})
