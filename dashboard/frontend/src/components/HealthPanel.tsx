import type { Snapshot } from '../types'

const PROTECTION: Record<string, string> = {
  off: 'pre-copy is off: the schedule is ignored, repair starts after the cut',
  idle: 'no cut in its lead window',
  last_cut: 'last cut started',
  copying: 'copying chunks to nodes that stay on',
  protected: 'PROTECTED: every chunk has its copies on nodes that stay on',
}

export function HealthPanel({ snap }: { snap: Snapshot }) {
  const h = snap.health
  const total = Math.max(1, h.histogram.full + h.histogram.two + h.histogram.one + h.histogram.zero)
  const rows: [string, number, string][] = [
    [`${h.desired_copies >= 3 ? '3+' : h.desired_copies + '+'} copies`, h.histogram.full, 'full'],
    ['2 copies', h.histogram.two, 'two'],
    ['1 copy (at risk)', h.histogram.one, 'one'],
    ['0 copies', h.histogram.zero, 'zero'],
  ]
  const p = h.protection
  let protection = PROTECTION[p.state]
  if (p.state === 'copying') protection += ` (${p.unprotected} chunk(s) to go)`
  if (p.state === 'protected' && p.seconds !== null) protection += ` after ${p.seconds.toFixed(1)} s`
  if (p.state === 'last_cut') protection += ` with ${p.unprotected} chunk(s) unprotected`

  return (
    <section className="panel">
      <h2>Health</h2>
      <p className="muted">
        {h.nodes_up} of {snap.nodes.length} nodes up, {h.nodes_staying} will stay on. Copies counted on nodes that stay on.
      </p>
      <div className="bars">
        {rows.map(([label, n, cls]) => (
          <div key={cls} className="bar-row">
            <span>{label}</span>
            <div className="bar"><div className={`fill ${cls}`} style={{ width: `${(100 * n) / total}%` }} /></div>
            <b>{n}</b>
          </div>
        ))}
      </div>
      <p className={`protection ${p.state}`}>{protection}</p>
      <dl className="stats">
        <dt>repairs</dt><dd>{h.repairs.in_flight} running, {h.repairs.done} done, {h.repairs.failed} failed</dd>
        <dt>chunks below target</dt><dd>{h.below_target}</dd>
        <dt>pre-copied</dt><dd>{h.precopied.copies} copies, {h.precopied.mb.toFixed(1)} MB</dd>
        <dt>trimmed afterwards</dt><dd>{h.trimmed} surplus copies</dd>
        <dt>at-risk chunk-seconds</dt><dd>{h.chunk_seconds.at_risk.toFixed(1)}</dd>
        <dt>unavailable chunk-seconds</dt><dd>{h.chunk_seconds.unavailable.toFixed(1)}</dd>
        <dt>last full recovery</dt><dd>{h.last_recovery === null ? '-' : `${h.last_recovery.toFixed(1)} s after the failure`}</dd>
      </dl>
    </section>
  )
}
