import type { EventRec } from '../types'

const KIND: Record<string, string> = {
  node_dead: 'bad', unprotected_at_cut: 'bad', repair_failed: 'bad', power_off: 'bad', crash_cmd: 'bad',
  node_leaving: 'warn', cut_scheduled: 'warn', repair_cancelled: 'warn',
  protected: 'good', recovered: 'good', node_alive: 'good', power_on: 'good', restore_cmd: 'good', trim_done: 'good',
}

export function EventFeed({ events }: { events: EventRec[] }) {
  return (
    <section className="panel">
      <h2>Events</h2>
      {events.length === 0 ? (
        <p className="muted">Nothing yet.</p>
      ) : (
        <ul className="events">
          {events.map((e) => (
            <li key={e.id} className={KIND[e.event] ?? ''}>
              <time>{e.time.toFixed(1)} s</time>
              <b>{e.event}</b>
              {e.node >= 0 && <span>node {e.node}</span>}
              <span className="muted">{e.detail}</span>
            </li>
          ))}
        </ul>
      )}
    </section>
  )
}
