import { api } from '../api'
import type { Act } from '../act'
import type { NodeInfo, Snapshot, ZoneInfo } from '../types'

const LABEL: Record<NodeInfo['state'], string> = { alive: 'ALIVE', leaving: 'LEAVING', off: 'OFF', dead: 'DEAD' }

function NodeCard({ n, act }: { n: NodeInfo; act: Act }) {
  return (
    <div className={`node ${n.state}`}>
      <div className="node-head">
        <strong>Node {n.rank}</strong>
        <span className={`badge ${n.state}`}>{LABEL[n.state]}</span>
      </div>
      <dl>
        <dt>heartbeat</dt>
        <dd>{n.state === 'alive' || n.state === 'leaving' ? `${n.heartbeat_age.toFixed(1)} s ago` : '-'}</dd>
        <dt>chunks</dt>
        <dd>{n.chunks}</dd>
        <dt>stored</dt>
        <dd>{n.mb.toFixed(1)} MB</dd>
      </dl>
      {n.power_off && <div className="muted small">zone has no power</div>}
      {n.crashed && <div className="muted small">crash simulated</div>}
      <div className="row">
        {n.crashed ? (
          <button onClick={() => act(api.restore(n.rank), `Restored node ${n.rank}`)}>Restore</button>
        ) : (
          <button className="danger" disabled={n.power_off} onClick={() => act(api.crash(n.rank), `Crashed node ${n.rank}`)}>
            Crash
          </button>
        )}
      </div>
    </div>
  )
}

function seconds(s: number): string {
  return `${Math.max(0, Math.ceil(s))} s`
}

function zoneNote(z: ZoneInfo): { text: string; cls: string } {
  if (!z.powered) return { text: z.cut && z.cut.ends_in < 3e7 ? `NO POWER, back in ${seconds(z.cut.ends_in)}` : 'NO POWER', cls: 'off' }
  if (z.cut && z.lead_window) return { text: `power off in ${seconds(z.cut.starts_in)}`, cls: 'leaving' }
  if (z.cut) return { text: `cut #${z.cut.id} in ${seconds(z.cut.starts_in)}`, cls: 'scheduled' }
  return { text: 'powered', cls: 'on' }
}

export function ZoneGrid({ snap, act }: { snap: Snapshot; act: Act }) {
  return (
    <section className="zones">
      {snap.zones.map((z) => {
        const note = zoneNote(z)
        return (
          <div key={z.zone} className={`zone ${z.powered ? '' : 'dark'}`}>
            <header>
              <h2>Zone {z.zone}</h2>
              <span className={`zone-note ${note.cls}`}>{note.text}</span>
              <button
                className={z.powered ? 'danger' : ''}
                onClick={() =>
                  act(api.zonePower(z.zone, !z.powered), (r) =>
                    r.warning ? `WARNING: ${r.warning}` : z.powered ? `Zone ${z.zone} power cut` : `Zone ${z.zone} power restored`,
                  )
                }
              >
                {z.powered ? 'Cut power' : 'Restore power'}
              </button>
            </header>
            <div className="nodes">
              {snap.nodes.filter((n) => n.zone === z.zone).map((n) => (
                <NodeCard key={n.rank} n={n} act={act} />
              ))}
            </div>
          </div>
        )
      })}
    </section>
  )
}
