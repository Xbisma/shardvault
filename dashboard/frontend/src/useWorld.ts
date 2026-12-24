import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react'
import { ApiError, api } from './api'
import type { EventRec } from './types'
import { ROWS, counts, placeChunks, stays, worldAt } from './world'
import type { Data, Sample } from './world'

export type Link = 'connecting' | 'ok' | 'coordinator_down' | 'api_down'

const POLL_MS = 1000
const HISTORY = 122 // samples, a little over 2 minutes
const MAX_EVENTS = 200

// Polls /snapshot once per second (decision D-031). Files, chunk places and events are only asked for
// when the snapshot says that something happened.
export function useWorld() {
  const [data, setData] = useState<Data | null>(null)
  const [link, setLink] = useState<Link>('connecting')
  const [history, setHistory] = useState<Sample[]>([])
  const [events, setEvents] = useState<EventRec[]>([]) // newest first
  const wake = useRef<(() => void) | null>(null)

  const refresh = useCallback(() => wake.current?.(), [])

  useEffect(() => {
    let stopped = false
    let timer: number | undefined
    let busy = false // never two requests in flight
    let again = false // a refresh was asked for while one was
    let last: Data | null = null
    let lastEvent = 0
    const ctrl = new AbortController()

    const tick = async () => {
      if (busy) {
        again = true
        return
      }
      busy = true
      try {
        const snap = await api.snapshot(ctrl.signal)
        const at = performance.now()
        const restarted = last !== null && snap.time < last.snap.time
        if (restarted) {
          lastEvent = 0
          setEvents([])
          setHistory([])
        }
        const old = last?.snap
        let next: Data = last ? { ...last, snap, at } : { snap, at, files: [], chunks: new Map(), windows: [] }
        if (!old || restarted || old.last_event_id !== snap.last_event_id || old.counts.chunks !== snap.counts.chunks) {
          const f = await api.files(ctrl.signal)
          next = {
            ...next,
            files: f.files,
            chunks: new Map(f.chunk_map.map((c) => [c.id, c])),
            windows: snap.nodes.map((n, i) =>
              placeChunks(last?.windows[i], ROWS[i], f.chunk_map.filter((c) => c.nodes.includes(n.rank)).map((c) => c.id))),
          }
        }
        if (snap.last_event_id > lastEvent) {
          const e = (await api.events(lastEvent, ctrl.signal)).events
          if (stopped) return
          if (e.length) {
            lastEvent = e[e.length - 1].id
            setEvents((prev) => [...e.slice().reverse(), ...prev].slice(0, MAX_EVENTS))
          }
        }
        if (stopped) return
        last = next
        const w = worldAt(next, 0)
        setData(next)
        setHistory((prev) => [...prev, { t: snap.time, counts: counts(w, stays(w)), dark: w.power.map((p) => !p) }].slice(-HISTORY))
        setLink('ok')
      } catch (err) {
        if (stopped || (err instanceof DOMException && err.name === 'AbortError')) return
        setLink(err instanceof ApiError && err.status === 503 ? 'coordinator_down' : 'api_down')
      } finally {
        busy = false
      }
      if (stopped) return
      timer = window.setTimeout(tick, again ? 0 : POLL_MS)
      again = false
    }

    wake.current = () => {
      window.clearTimeout(timer)
      void tick()
    }
    void tick()
    return () => {
      stopped = true
      ctrl.abort()
      window.clearTimeout(timer)
    }
  }, [])

  return { data, link, history, events, refresh }
}

// The current time for countdowns, ten times per second (once per second with reduced motion).
export function useNow(): number {
  const [now, setNow] = useState(() => performance.now())
  useEffect(() => {
    const calm = window.matchMedia('(prefers-reduced-motion: reduce)').matches
    const id = window.setInterval(() => setNow(performance.now()), calm ? 1000 : 100)
    return () => window.clearInterval(id)
  }, [])
  return now
}

export interface Flight {
  key: number
  chunk: string
  from: number
  to: number
  start: number
}

export const FLIGHT_MS = 1600
const FLIGHT_GAP_MS = 550 // at most three in the air
const MAX_FLIGHTS = 12 // a long rebuild shows the first ones only

// A real copy between two nodes takes a few hundredths of a second. Each one is replayed slowly,
// so that people can see which chunk went where.
export function useFlights(events: EventRec[], time: number): Flight[] {
  const [flights, setFlights] = useState<Flight[]>([])
  const seen = useRef(0)
  const clock = useRef(time)
  // Layout effects: a window must not light up for one frame before its parcel has left.
  useLayoutEffect(() => {
    clock.current = time
  }, [time])

  useLayoutEffect(() => {
    const fresh = events.filter((e) => e.id > seen.current && e.event === 'repair_done' && clock.current - e.time < 5).reverse()
    seen.current = events[0]?.id ?? 0
    if (!fresh.length) return
    const now = performance.now()
    setFlights((prev) => {
      let start = Math.max(now, (prev.at(-1)?.start ?? -Infinity) + FLIGHT_GAP_MS) - FLIGHT_GAP_MS
      const more = fresh.map((e) => ({
        key: e.id, chunk: e.detail.slice(0, 8), from: Number(/from=(\d+)/.exec(e.detail)?.[1]), to: e.node, start: (start += FLIGHT_GAP_MS),
      }))
      return [...prev, ...more].slice(0, MAX_FLIGHTS)
    })
  }, [events])

  useEffect(() => {
    if (!flights.length) return
    const id = window.setTimeout(() => setFlights((f) => f.slice(1)), flights[0].start + FLIGHT_MS - performance.now())
    return () => window.clearTimeout(id)
  }, [flights])

  return flights
}
