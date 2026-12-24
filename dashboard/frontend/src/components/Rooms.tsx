// The rooms below the city: files, copies, planned cuts, the log and the totals.
import { useMemo, useState } from 'react'
import type { CSSProperties, FormEvent } from 'react'
import { api, uploadFile } from '../api'
import type { EventRec, Health } from '../types'
import { useNow } from '../useWorld'
import { MB, ZONES, counts, drawHistory, logLines, openable, plural, secs, size, stays, worldAt } from '../world'
import type { Data, Sample, World } from '../world'

const LEVELS = [['3+ copies', '#109c80'], ['2 copies', '#d0a024'], ['1 copy', '#cf5a22'], ['0 copies', '#b8458c']]
const MAX_BOXES = 240 // per node and file

const errorText = (err: unknown) => {
  const text = err instanceof Error ? err.message : String(err)
  return text.charAt(0).toUpperCase() + text.slice(1)
}

interface FilesProps {
  w: World
  turning: boolean
  selected: string | null
  setSelected: (name: string | null) => void
  hot: string | null
  setHot: (chunk: string | null) => void
  refresh: () => void
}

export function FilesRoom({ w, turning, selected, setSelected, hot, setHot, refresh }: FilesProps) {
  const [problem, setProblem] = useState('')
  const [confirming, setConfirming] = useState<string | null>(null)
  const [sending, setSending] = useState<{ name: string; part: number } | null>(null)

  const upload = async (input: HTMLInputElement) => {
    const file = input.files?.[0]
    if (!file) return
    setProblem('')
    setSending({ name: file.name, part: 0 })
    try {
      await uploadFile(file, (part) => setSending({ name: file.name, part }))
      setSelected(file.name)
    } catch (err) {
      setProblem(`${file.name} was not stored. ${errorText(err)}`)
    }
    setSending(null)
    input.value = ''
    refresh()
  }

  const remove = async (name: string) => {
    if (confirming !== name) {
      setConfirming(name)
      return
    }
    setConfirming(null)
    setProblem('')
    try {
      await api.deleteFile(name)
      if (selected === name) setSelected(null)
    } catch (err) {
      setProblem(`${name} was not deleted. ${errorText(err)}`)
    }
    refresh()
  }

  const download = (name: string) => {
    const a = document.createElement('a')
    a.href = api.downloadUrl(name)
    a.download = name
    a.click()
  }

  return (
    <section className="room files" aria-label="Files">
      <div className="lamp" aria-hidden="true" />
      <div className="vault">
        <svg aria-hidden="true" viewBox="0 0 160 160" width="138" height="138">
          <circle cx="80" cy="80" r="78" fill="#29444e" /><circle cx="80" cy="80" r="68" fill="#8fa9b0" /><circle cx="80" cy="80" r="60" fill="#5c7a84" />
          <circle cx="80" cy="80" r="73" fill="none" stroke="#bbd0d4" strokeWidth="6" strokeDasharray="6 32.22" />
          <circle cx="80" cy="80" r="49" fill="#49666f" /><path d="M80 31a49 49 0 0 1 49 49h-9a40 40 0 0 0-40-40z" fill="#7f9ba3" />
          <g className={turning ? 'wheel turning' : 'wheel'} strokeLinecap="round">
            <path d="M80 38V122M43.6 59l72.8 42M43.6 101l72.8-42" stroke="#0b2a33" strokeWidth="13" />
            <path d="M80 38V122M43.6 59l72.8 42M43.6 101l72.8-42" stroke="#e6efef" strokeWidth="7" />
            <circle cx="80" cy="38" r="8" fill="#ffc85a" />
          </g>
          <circle cx="80" cy="80" r="17" fill="#0b2a33" /><circle cx="80" cy="80" r="11" fill="#ffc85a" />
        </svg>
        <div>
          <h2 className="h">Files</h2>
          <p className="soft">
            {w.files.length ? `${plural(w.files.length, 'file')} in ${plural(w.chunks.size, 'unique chunk')}. Each lit box is one stored copy.` : 'Nothing stored yet.'}
          </p>
        </div>
      </div>
      {problem && <p className="problem" role="status">{problem}</p>}
      {!w.files.length && <p style={{ margin: 0 }}>The vault is empty. Upload a file and its chunks light up in all three zones.</p>}
      <div className="file-list">
        {w.files.map((f) => {
          const few = f.chunk_ids.length <= 8
          const ids = f.chunk_ids.slice(0, MAX_BOXES)
          const on = selected === f.name
          const held = (rank: number) => f.chunk_ids.filter((id) => w.chunks.get(id)?.nodes.includes(rank)).length
          return (
            <article key={f.name} className="file">
              <div className="file-head">
                <h3>{f.name}</h3>
                <span>{size(f.size)}, {plural(f.chunks, 'chunk')}, version {f.version}</span>
              </div>
              <div
                className="racks" role="img"
                aria-label={`Where each chunk lives: ${w.nodes.map((n) => `node ${n.rank} holds ${held(n.rank)} of ${f.chunks}`).join(', ')}`}
              >
                {ZONES.map((name, z) => (
                  <div key={name} className="rack">
                    <div className="rack-head"><strong>Zone {name}</strong><span>{w.power[z] ? '' : 'No power'}</span></div>
                    {w.nodes.filter((n) => n.z === z).map((n) => (
                      <div key={n.rank} className={n.up ? undefined : 'down'}>
                        <div className={n.crashed ? 'shelf-name crashed' : 'shelf-name'}>Node {n.rank}{n.crashed && ', crashed'}</div>
                        <div className={few ? 'shelf' : 'shelf many'}>
                          {ids.map((id, i) => {
                            const has = w.chunks.get(id)?.nodes.includes(n.rank)
                            return (
                              <div
                                key={i} className={`box${has ? ' full' : ''}${hot === id ? ' hot' : ''}`} title={`Chunk ${id}${has ? '' : ', not on this node'}`}
                                onMouseEnter={() => setHot(id)} onMouseLeave={() => setHot(null)}
                              >
                                {has && few && id.slice(0, 4)}
                              </div>
                            )
                          })}
                        </div>
                      </div>
                    ))}
                  </div>
                ))}
              </div>
              {f.chunks > MAX_BOXES && <p className="soft">The racks show the first {MAX_BOXES} chunks of this file.</p>}
              <div className="file-buttons">
                <button type="button" className={on ? 'nite up' : 'nite'} aria-pressed={on} onClick={() => setSelected(on ? null : f.name)}>
                  {on ? 'Stop showing' : 'Show in the city'}
                </button>
                <button type="button" className="nite" disabled={!openable(w, f)} onClick={() => download(f.name)}>Download</button>
                <button type="button" className="nite" onClick={() => void remove(f.name)}>{confirming === f.name ? 'Delete for good' : 'Delete'}</button>
              </div>
            </article>
          )
        })}
      </div>
      <label className="drop">
        <svg aria-hidden="true" width="44" height="44" viewBox="0 0 44 44">
          <rect width="44" height="44" rx="6" fill="#ffc85a" /><path d="M22 32V13M13.5 21 22 12.5 30.5 21" fill="none" stroke="#0b2a33" strokeWidth="4" />
        </svg>
        <span>
          <strong>{sending ? `Uploading ${sending.name}` : 'Upload a file'}</strong><br />
          <span>
            {!sending ? 'Drop it here or choose one. Each 1 MB chunk gets three copies.' : sending.part < 1 ? `${Math.round(sending.part * 100)}% sent` : 'Making three copies of every chunk.'}
          </span>
        </span>
        <input type="file" disabled={sending !== null} onChange={(e) => void upload(e.currentTarget)} />
      </label>
    </section>
  )
}

export function CopiesRoom({ w, history }: { w: World; history: Sample[] }) {
  const [cursor, setCursor] = useState<number | null>(null)
  const chart = useMemo(() => drawHistory(history), [history])
  const n = counts(w, stays(w))
  const up = w.nodes.filter((x) => x.up).length
  const staying = w.nodes.filter(stays(w)).length

  let text = 'Bars marked A, B and C show when each zone was dark. Point at the chart for a moment’s counts.'
  if (cursor !== null) {
    const at = (history.at(-1)?.t ?? 0) - (120 - cursor)
    const h = history.findLast((x) => x.t <= at + 0.01)
    const parts = h?.counts.flatMap((k, i) => (k ? [`${k} with ${['3 or more copies', '2 copies', '1 copy', 'no copies'][i]}`] : []))
    const dark = ZONES.filter((_, z) => h?.dark[z])
    text = !parts ? 'No readings yet at that time.'
      : `${Math.round(120 - cursor)} s ago: ${parts.join(', ') || 'no chunks stored'}${dark.length ? `. Dark: zone ${dark.join(', ')}` : ''}`
  }

  return (
    <section className="room copies" aria-label="Copies that will stay on">
      <div className="lamp cool" aria-hidden="true" />
      <h2 className="h">Copies that will stay on</h2>
      <p className="soft">{up} of 6 nodes are running and {staying} will stay on. Only copies on those {staying} count here.</p>
      <div className="battery">
        <div className="cells" role="img" aria-label={LEVELS.map(([name], i) => `${name}: ${n[i]}`).join(', ')}>
          {LEVELS.map(([name, color], i) => n[i] > 0 && <div key={name} style={{ '--level': color, flex: `${n[i]} 0 0px` } as CSSProperties} />)}
        </div>
        <div className="pin" aria-hidden="true" />
      </div>
      <div className="levels">
        {LEVELS.map(([name, color], i) => (
          <div key={name} style={{ '--level': color } as CSSProperties}>
            <div className={n[i] ? 'level-n' : 'level-n none'}>{n[i]}</div>
            <div className="level-name"><span aria-hidden="true" />{name}</div>
          </div>
        ))}
      </div>
      <h3>Last two minutes</h3>
      <div className="chart">
        <div aria-hidden="true">
          <span style={{ top: 0 }}>{chart.max}</span><span style={{ top: 146 }}>0</span>
          {ZONES.map((name, z) => <span key={name} style={{ top: 172 + z * 19 }}>{name}</span>)}
        </div>
        <svg
          role="img" aria-label="Chunks by number of copies over the last two minutes, with the times each zone was dark"
          viewBox="0 0 120 226" preserveAspectRatio="none"
          onMouseMove={(e) => { const r = e.currentTarget.getBoundingClientRect(); setCursor(Math.max(0, Math.min(120, ((e.clientX - r.left) / r.width) * 120))) }}
          onMouseLeave={() => setCursor(null)}
        >
          <rect width="120" height="160" fill="#123644" />
          {chart.areas.map((d, i) => <path key={i} d={d} fill={LEVELS[i][1]} />)}
          <path d="M0 171h120v12H0zM0 190h120v12H0zM0 209h120v12H0z" fill="#ffc85a" opacity=".28" />
          <path d={chart.dark} fill="#020a0e" />
          {cursor !== null && <rect x={cursor} width="0.6" height="226" fill="#fff" />}
        </svg>
      </div>
      <p className="soft">{text}</p>
    </section>
  )
}

export interface CutForm {
  z: number
  at: string
  dur: string
}

interface CutsProps {
  data: Data
  live: boolean
  form: CutForm
  setForm: (form: CutForm) => void
  plan: (z: number, startsIn: number, duration: number) => Promise<string> // gives the problem, or ''
  act: (call: Promise<unknown>) => Promise<boolean>
}

export function CutsRoom({ data, live, form, setForm, plan, act }: CutsProps) {
  const now = useNow()
  const [problem, setProblem] = useState('')
  const w = worldAt(data, live ? Math.max(0, now - data.at) / 1000 : 0)
  // Zones switched off by hand are shown at their switch, not on this board.
  const cuts = w.cuts.filter((c) => !c.manual)
    .sort((a, b) => Number(a.state === 'done') - Number(b.state === 'done') || (a.state === 'done' ? b.startsIn - a.startsIn : a.startsIn - b.startsIn))
    .slice(0, 6)

  const submit = async (e: FormEvent) => {
    e.preventDefault()
    setProblem(await plan(form.z, Number(form.at), Number(form.dur)))
  }

  return (
    <section className="room cuts" aria-label="Planned power cuts">
      <div className="lamp" aria-hidden="true" />
      <h2 className="h">Planned power cuts</h2>
      <form className="cut-form" noValidate onSubmit={(e) => void submit(e)}>
        <label>Zone
          <select className="fld" value={form.z} onChange={(e) => setForm({ ...form, z: Number(e.target.value) })}>
            {ZONES.map((name, z) => <option key={name} value={z}>{name}</option>)}
          </select>
        </label>
        <label>Starts in (s)<input className="fld" type="number" min="1" max="3600" value={form.at} onChange={(e) => setForm({ ...form, at: e.target.value })} /></label>
        <label>Lasts (s)<input className="fld" type="number" min="1" max="3600" value={form.dur} onChange={(e) => setForm({ ...form, dur: e.target.value })} /></label>
        <button type="submit" className="nite up">Plan cut</button>
      </form>
      {problem && <p className="problem" role="status">{problem}</p>}
      <div className="board">
        <table className="tb">
          <thead><tr><th scope="col">Zone</th><th scope="col">Status</th><th scope="col">Lasts</th><th scope="col"><br /></th></tr></thead>
          <tbody>
            {cuts.map((c) => (
              <tr key={c.id}>
                <th scope="row"><span className="flap">Zone {ZONES[c.z]}</span></th>
                <td>
                  <span className={`flap ${c.state}`}>
                    {c.state === 'done' ? 'Finished' : c.state === 'on' ? `Dark, ${secs(c.endsIn)} left` : `Starts in ${secs(c.startsIn)}`}
                  </span>
                </td>
                <td><span className="flap">{Math.round(c.duration)} s</span></td>
                <td><button type="button" className="nite" aria-label={`Remove the zone ${ZONES[c.z]} cut`} onClick={() => void act(api.removeCut(c.id))}>Remove</button></td>
              </tr>
            ))}
            {Array.from({ length: Math.max(0, 5 - cuts.length) }, (_, i) => (
              <tr key={`blank${i}`} aria-hidden="true">
                {[0, 1, 2].map((k) => <td key={k}><span className="flap">{'\u00a0'}</span></td>)}
                <td className="empty"><br /></td>
              </tr>
            ))}
          </tbody>
        </table>
      </div>
    </section>
  )
}

export function LogRoom({ events, w }: { events: EventRec[]; w: World }) {
  const lines = logLines(events, (rank) => w.nodes[rank - 1]?.z ?? 0)
  return (
    <section className="room log" aria-label="What happened">
      <div className="lamp" aria-hidden="true" />
      <h2 className="h">What happened</h2>
      <div className="printer" aria-hidden="true"><span /><span /></div>
      <ol className="paper" tabIndex={0} aria-label="Event log, newest first">
        {lines.slice(0, 40).map((l, i) => (
          <li key={l.id} className={(lines.length - i) % 2 ? 'odd' : undefined}>
            <span>{l.time.toFixed(l.time < 10000 ? 1 : 0)} s</span><span className={`tone${l.tone}`}>{l.text}</span>
          </li>
        ))}
      </ol>
      <div className="torn" aria-hidden="true" />
    </section>
  )
}

export function Totals({ health: h }: { health: Health }) {
  const copies = (n: number): [string, string] => [String(n), n === 1 ? 'copy' : 'copies']
  const chunkSeconds = (n: number): [string, string] => [n.toFixed(1), 'chunk-seconds']
  const facts: [string, [string, string]][] = [
    ['Unprotected when the last cut began', [String(h.last_cut_unprotected), h.last_cut_unprotected === 1 ? 'chunk' : 'chunks']],
    ['Copied ahead of cuts', [String(h.precopied.copies), size(h.precopied.mb * MB)]],
    ['Copies made in total', copies(h.repairs.done)],
    ['Extra copies cleared', copies(h.trimmed)],
    ['Copies that failed', copies(h.repairs.failed)],
    ['Time on a single copy', chunkSeconds(h.chunk_seconds.at_risk)],
    ['Time unavailable', chunkSeconds(h.chunk_seconds.unavailable)],
  ]
  return (
    <section className="room totals" aria-label="Totals">
      <dl className="meters">
        {facts.map(([name, [value, unit]]) => {
          const digits = value.replace('.', '').padStart(4, '0')
          return (
            <div key={name}>
              <dd>
                <span className="digits" role="img" aria-label={value}>
                  {[...digits].map((d, i) => <span key={i} className={value.includes('.') && i === digits.length - 1 ? 'dig tenth' : 'dig'}>{d}</span>)}
                </span>
                <span className="unit">{unit}</span>
              </dd>
              <dt>{name}</dt>
            </div>
          )
        })}
      </dl>
    </section>
  )
}
