import { useCallback, useEffect, useRef, useState } from 'react'
import { ApiError, api } from './api'
import type { EventRec, Sample, Snapshot } from './types'

export type Link = 'connecting' | 'ok' | 'coordinator_down' | 'api_down'

const POLL_MS = 1000
const HISTORY = 120 // samples = 2 minutes
const MAX_EVENTS = 200

// Polls /snapshot (and the new events) once per second (decision D-031) and keeps the chart history.
export function useSnapshot() {
  const [snapshot, setSnapshot] = useState<Snapshot | null>(null)
  const [link, setLink] = useState<Link>('connecting')
  const [history, setHistory] = useState<Sample[]>([])
  const [events, setEvents] = useState<EventRec[]>([])
  const lastEvent = useRef(0)
  const wake = useRef<(() => void) | null>(null)

  const refresh = useCallback(() => wake.current?.(), [])

  useEffect(() => {
    let stopped = false
    let timer: number | undefined
    let busy = false // never two requests in flight (a manual refresh during a tick is skipped)
    const ctrl = new AbortController()

    const tick = async () => {
      if (busy) return
      busy = true
      try {
        const s = await api.snapshot(ctrl.signal)
        if (stopped) return
        setSnapshot(s)
        setLink('ok')
        const h = s.health.histogram
        setHistory((prev) => [...prev, { t: s.time, ...h }].slice(-HISTORY))
        if (s.last_event_id < lastEvent.current) lastEvent.current = 0 // the coordinator restarted
        if (s.last_event_id > lastEvent.current) {
          const e = await api.events(lastEvent.current, ctrl.signal)
          if (stopped) return
          if (e.events.length) {
            lastEvent.current = e.events[e.events.length - 1].id
            setEvents((prev) => [...e.events.slice().reverse(), ...prev].slice(0, MAX_EVENTS))
          }
        }
      } catch (err) {
        if (stopped || (err instanceof DOMException && err.name === 'AbortError')) return
        setLink(err instanceof ApiError && err.status === 503 ? 'coordinator_down' : 'api_down')
      } finally {
        busy = false
      }
      if (!stopped) timer = window.setTimeout(tick, POLL_MS)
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

  return { snapshot, link, history, events, refresh }
}
