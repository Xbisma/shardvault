import type { Sample } from '../types'

const W = 600
const H = 150
const PAD = { l: 34, r: 8, t: 8, b: 18 }
const MAX_SAMPLES = 120
const SERIES = [
  { key: 'full', label: '3+ copies', cls: 'full' },
  { key: 'two', label: '2 copies', cls: 'two' },
  { key: 'one', label: '1 copy', cls: 'one' },
  { key: 'zero', label: '0 copies', cls: 'zero' },
] as const

// Stacked area of how many chunks have 3+, 2, 1 and 0 copies on nodes that stay on, last 2 minutes.
export function CopiesChart({ history }: { history: Sample[] }) {
  const n = history.length
  const total = Math.max(1, ...history.map((s) => s.full + s.two + s.one + s.zero))
  const x = (i: number) => PAD.l + ((MAX_SAMPLES - n + i) / (MAX_SAMPLES - 1)) * (W - PAD.l - PAD.r)
  const y = (v: number) => PAD.t + (1 - v / total) * (H - PAD.t - PAD.b)

  const areas = SERIES.map((s, k) => {
    if (n < 2) return null
    const lower = (i: number) => SERIES.slice(0, k).reduce((a, q) => a + history[i][q.key], 0)
    const upper = (i: number) => lower(i) + history[i][s.key]
    const top = history.map((_, i) => `${x(i).toFixed(1)},${y(upper(i)).toFixed(1)}`)
    const bottom = history.map((_, i) => `${x(i).toFixed(1)},${y(lower(i)).toFixed(1)}`).reverse()
    return <polygon key={s.key} className={`area ${s.cls}`} points={[...top, ...bottom].join(' ')} />
  })

  return (
    <section className="panel">
      <h2>Copies over time</h2>
      {n < 2 ? (
        <p className="muted">Collecting data...</p>
      ) : (
        <svg viewBox={`0 0 ${W} ${H}`} role="img" aria-label="Chunks by number of copies that stay on, last two minutes">
          {[0, 0.5, 1].map((f) => (
            <g key={f}>
              <line className="grid" x1={PAD.l} x2={W - PAD.r} y1={y(total * f)} y2={y(total * f)} />
              <text className="axis" x={PAD.l - 4} y={y(total * f) + 3} textAnchor="end">{Math.round(total * f)}</text>
            </g>
          ))}
          {areas}
          <text className="axis" x={PAD.l} y={H - 4}>-2 min</text>
          <text className="axis" x={W - PAD.r} y={H - 4} textAnchor="end">now</text>
        </svg>
      )}
      <div className="legend">
        {SERIES.map((s) => (
          <span key={s.key}><i className={`swatch ${s.cls}`} />{s.label}</span>
        ))}
      </div>
    </section>
  )
}
