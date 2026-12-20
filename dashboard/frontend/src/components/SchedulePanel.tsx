import { useState } from 'react'
import { api } from '../api'
import type { Act } from '../act'
import type { CutInfo, Snapshot } from '../types'

const STATUS_TEXT = (c: CutInfo, precopy: boolean): string => {
  switch (c.status) {
    case 'scheduled':
      return `copying starts in ${Math.ceil(c.lead_starts_in)} s, power off in ${Math.ceil(c.starts_in)} s`
    case 'lead':
      return precopy ? `LEAD WINDOW: copying, power off in ${Math.ceil(c.starts_in)} s` : `lead window ignored (pre-copy off), power off in ${Math.ceil(c.starts_in)} s`
    case 'off':
      return c.duration > 3e7 ? 'POWER OFF until restored' : `POWER OFF, back in ${Math.ceil(c.ends_in)} s`
    default:
      return 'done'
  }
}

export function SchedulePanel({ snap, act }: { snap: Snapshot; act: Act }) {
  const [zone, setZone] = useState('B')
  const [mode, setMode] = useState<'in' | 'at'>('in')
  const [when, setWhen] = useState('15')
  const [duration, setDuration] = useState('20')

  const dur = Number(duration)
  const delay = Number(when)
  const whenOk = mode === 'in' ? when.trim() !== '' && Number.isFinite(delay) && delay >= 0 : /^([01]?\d|2[0-3]):[0-5]\d$/.test(when)
  const durOk = duration.trim() !== '' && Number.isFinite(dur) && dur > 0
  const valid = whenOk && durOk

  const submit = async (e: React.FormEvent) => {
    e.preventDefault()
    if (!valid) return
    const body = mode === 'in' ? { zone, in_s: delay, duration_s: dur } : { zone, at: when, duration_s: dur }
    await act(api.addCut(body), (r) => (r.warning ? `WARNING: ${r.warning}` : `Cut scheduled for zone ${zone}`))
  }

  return (
    <section className="panel">
      <h2>Load-shedding schedule</h2>
      <form className="grid-form" onSubmit={submit}>
        <label>
          Zone
          <select value={zone} onChange={(e) => setZone(e.target.value)}>
            <option>A</option>
            <option>B</option>
            <option>C</option>
          </select>
        </label>
        <label>
          Starts
          <select
            value={mode}
            onChange={(e) => {
              const m = e.target.value as 'in' | 'at'
              setMode(m)
              setWhen(m === 'in' ? '15' : '18:30')
            }}
          >
            <option value="in">in (seconds)</option>
            <option value="at">at (HH:MM)</option>
          </select>
        </label>
        <label>
          {mode === 'in' ? 'Seconds from now' : 'Time'}
          <input value={when} onChange={(e) => setWhen(e.target.value)} className={whenOk ? '' : 'invalid'} />
        </label>
        <label>
          Duration (s)
          <input value={duration} onChange={(e) => setDuration(e.target.value)} className={durOk ? '' : 'invalid'} />
        </label>
        <button type="submit" disabled={!valid}>Add cut</button>
      </form>

      {snap.cuts.length === 0 ? (
        <p className="muted">No cuts scheduled.</p>
      ) : (
        <table>
          <thead>
            <tr><th>#</th><th>zone</th><th>duration</th><th>status</th><th /></tr>
          </thead>
          <tbody>
            {snap.cuts.map((c) => (
              <tr key={c.id} className={`cut ${c.status}`}>
                <td>{c.id}</td>
                <td>{c.zone}</td>
                <td>{c.duration > 3e7 ? 'until restored' : `${Math.round(c.duration)} s`}</td>
                <td>{STATUS_TEXT(c, snap.precopy)}</td>
                <td><button onClick={() => act(api.removeCut(c.id), `Cut #${c.id} removed`)}>Remove</button></td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </section>
  )
}
