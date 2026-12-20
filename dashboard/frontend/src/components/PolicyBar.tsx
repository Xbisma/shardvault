import { useState } from 'react'
import { api } from '../api'
import type { Act } from '../act'
import type { Snapshot } from '../types'

export function PolicyBar({ snap, act }: { snap: Snapshot; act: Act }) {
  // While the user types, `draft` holds the text; otherwise the field follows the coordinator.
  const [draft, setDraft] = useState<string | null>(null)
  const lead = draft ?? String(snap.lead)

  const leadNum = Number(lead)
  const leadValid = lead.trim() !== '' && Number.isFinite(leadNum) && leadNum >= 0

  return (
    <section className="panel policy">
      <label className="switch" title="On: copy chunks to zones that stay powered before a scheduled cut. Off: ignore the schedule (Phase 2 behaviour).">
        <input type="checkbox" checked={snap.precopy} onChange={(e) => act(api.settings({ precopy: e.target.checked }), `Pre-copy ${e.target.checked ? 'ON' : 'OFF'}`)} />
        <span className="slider" />
        <strong>Pre-emptive replication {snap.precopy ? 'ON' : 'OFF'}</strong>
      </label>
      <form
        className="inline"
        onSubmit={(e) => {
          e.preventDefault()
          if (leadValid) void act(api.settings({ lead_s: leadNum }), `Lead time ${leadNum} s`).then(() => setDraft(null))
        }}
      >
        <label>
          Lead time (s)
          <input
            type="number"
            min={0}
            step={1}
            value={lead}
            onChange={(e) => setDraft(e.target.value)}
            onBlur={() => leadNum === snap.lead && setDraft(null)}
            className={leadValid ? '' : 'invalid'}
          />
        </label>
        <button type="submit" disabled={!leadValid || leadNum === snap.lead}>Set</button>
      </form>
      <span className="muted">
        {snap.counts.files} file(s), {snap.counts.chunks} unique chunk(s)
      </span>
    </section>
  )
}
