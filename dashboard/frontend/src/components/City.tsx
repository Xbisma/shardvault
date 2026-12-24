// The city: the sky with the planned cuts, one house per node, and the street with the switches.
import { useEffect, useRef, useState } from 'react'
import type { CSSProperties, MouseEvent } from 'react'
import { api } from '../api'
import { FLIGHT_MS, useNow } from '../useWorld'
import type { Flight, Link } from '../useWorld'
import { ROWS, ZONES, headline, plural, secs, size, worldAt } from '../world'
import type { Data, Node, World } from '../world'

const PX = 5 // pixels per second in the sky
const NOW = 260 // height of the "now" line
const SPAN = 60 // seconds the sky shows

const PAINT = [['#cf7660', '#8e4738'], ['#5fa086', '#386a57'], ['#ddaa58', '#99692a'], ['#7199c6', '#43648c'], ['#b07ba6', '#744a6c'], ['#dccb9c', '#98855a']]
// What stands on each roof: a block, a tank, thin lines, and laundry or a door.
const ROOF = [
  { a: 'M14 56V30H62V56Z', b: 'M24 30V12q12-5 24 0V30Z', l: 'M120 56V14M108 20H132M112 28H128', c: 'M0 0' },
  { a: 'M98 56V32H148V56Z', b: 'M106 32V14q14-5 28 0V32Z', l: 'M12 56V32M80 56V32M12 35Q46 44 80 35', c: 'M22 38h13v14h-13zM41 40h10v11h-10zM58 39h13v11h-13z' },
  { a: 'M10 56V26H64V56Z', b: 'M84 50V32q14-5 28 0V50Z', l: 'M88 50V56M108 50V56M140 56V8M132 14H148M134 21H146', c: 'M0 0' },
  { a: 'M92 56V28H150V56Z', b: 'M104 28V12q13-5 26 0V28ZM26 26q2 20 24 18Z', l: 'M40 56V40M38 34l10-10', c: 'M0 0' },
  { a: 'M12 56V32H58V56Z', b: 'M76 52l10-22h56l-10 22z', l: 'M86 56V50M134 56V40', c: 'M20 38h12v18h-12z' },
  { a: 'M96 56V30H150V56Z', b: 'M18 50V30q15-5 30 0V50Z', l: 'M22 50V56M44 50V56M112 30V6M104 12H120', c: 'M0 0' },
]
const FAR = [
  'M0 200V96H24V70H58V104H80V54H92V40H112V54H124V110H150V82H186V60H214V98H238V44H270V88H300V200Z',
  'M0 200V88H34V58H62V92H90V72H118V36H130V24H140V36H152V96H184V66H222V104H246V80H276V52H300V200Z',
  'M0 200V52H26V94H52V76H88V42H118V100H142V62H172V84H200V34H232V90H262V68H300V200Z',
]
const NEAR = [
  'M0 200V70H20V52H46V92H74V74H108V34H128V84H140V96H164V62H196V84H226V50H256V78H300V200Z',
  'M0 200V78H28V96H56V48H88V74H126V90H156V56H170V42H190V56H206V88H244V66H300V200Z',
  'M0 200V78H36V44H70V82H112V66H132V94H160V52H198V76H232V38H262V70H300V200Z',
]
const FLAT = 'M0 12H100'
const BEAT = 'M0 12H30l4-3 4 3h6l3 5 5-15 5 19 4-9h6l5-4 5 4H100'

export interface CityProps {
  data: Data
  link: Link
  flights: Flight[]
  copying: boolean
  lit: string[] | null // chunks to point out; all other windows are dimmed
  setHot: (chunk: string | null) => void
  act: (call: Promise<unknown>) => Promise<boolean>
  planCut: (z: number, startsIn: number) => void
  restart: () => void
}

export function City(props: CityProps) {
  const { data, link, copying, act } = props
  const now = useNow()
  // Without a connection the clock stands still at the last thing we heard.
  const w = worldAt(data, link === 'ok' ? Math.max(0, now - data.at) / 1000 : 0)
  const [line1, line2] =
    link === 'connecting' ? ['Looking for the storage nodes.', 'One moment.']
    : link === 'api_down' ? ['The dashboard server is not answering.', 'Start it on port 8000 and this page reconnects by itself.']
    : link === 'coordinator_down' ? ['The storage program is not running.', 'Start it and this page reconnects by itself.']
    : headline(w, copying)

  return (
    <>
      <section className="sky" aria-label="Zones and planned power cuts">
        <div className="moon wide" aria-hidden="true" />
        <div className="top">
          <div className="bar">
            <div className="brand">
              <svg aria-hidden="true" width="30" height="34" viewBox="0 0 30 34">
                <path d="M0 34V8L15 0l15 8v26z" fill="#ffc85a" />
                <path d="M6 13h7v7H6zM17 13h7v7h-7zM6 24h7v10H6z" fill="#0b2a33" />
                <path d="M17 24h7v7h-7z" fill="#fff6dc" />
              </svg>
              <span>ShardVault</span>
            </div>
            <div className="controls">
              <button type="button" role="switch" aria-checked={w.pre} className="switch" onClick={() => void act(api.settings({ precopy: !w.pre }))}>
                <span className="track" aria-hidden="true"><span /></span>
                <span className="text">Copy ahead of cuts is {w.pre ? 'on' : 'off'}</span>
              </button>
              <button type="button" className="nite" title="Restarts every node, restores power, clears the plan. Your files stay." onClick={props.restart}>
                Restart simulation
              </button>
            </div>
          </div>
          <h1><span>{line1}</span><span>{line2}</span></h1>
        </div>
        <Sky {...props} w={w} />
      </section>
      <Street w={w} act={act} />
    </>
  )
}

function Sky({ w, data, flights, lit, setHot, act, planCut }: CityProps & { w: World }) {
  const [ghost, setGhost] = useState<{ z: number; s: number } | null>(null)
  const [lead, setLead] = useLead(w.lead, act)
  const leadY = Math.min(SPAN, lead)
  const up = new Set(w.nodes.filter((n) => n.up).map((n) => n.rank))
  const flying = flights.filter((f) => up.has(f.from) && up.has(f.to))
  const arriving = new Set(flying.map((f) => `${f.to} ${f.chunk}`))

  return (
    <div className="view">
      <div className="axis">
        {[60, 45, 30, 15].map((s) => <div key={s} className="tk" style={{ bottom: NOW - 9 + s * PX }}>{s} s</div>)}
        <div className="tk" style={{ bottom: NOW - 8, fontWeight: 700 }}>now</div>
        <input
          className="lead" type="range" min="0" max={SPAN} step="1" value={leadY}
          onChange={(e) => setLead(Math.max(5, Number(e.target.value)))}
          aria-label="Seconds before a cut that copying starts"
        />
      </div>
      <div className="thirds">
        <div className="hours" aria-hidden="true" />
        {ZONES.map((name, z) => {
          const plans = w.cuts.filter((c) => c.z === z && c.state !== 'done').sort((a, b) => a.startsIn - b.startsIn)
          const on = plans.find((c) => c.state === 'on')
          const next = plans.find((c) => c.state === 'planned')
          return (
            <div key={name} className={w.power[z] ? 'zone' : 'zone off'}>
              <button
                type="button" className="plan" aria-label={`Plan a cut for zone ${name} in 30 seconds`}
                onClick={(e) => { planCut(z, e.detail ? secondsAt(e) : 30); setGhost(null) }}
                onMouseMove={(e) => setGhost({ z, s: secondsAt(e) })}
                onMouseLeave={() => setGhost(null)}
              />
              <svg className="skyline far" aria-hidden="true" viewBox="0 0 300 200" preserveAspectRatio="none"><path d={FAR[z]} fill="#7c7c8c" /></svg>
              {plans.map((c) => {
                if (c.startsIn >= SPAN) return null
                const from = NOW + Math.max(0, c.startsIn) * PX
                const to = NOW + Math.min(SPAN, c.endsIn) * PX
                if (c.state === 'on') return <div key={c.id} className="night" style={{ bottom: 0, height: c.manual ? 560 : to }} />
                return (
                  <div key={c.id} style={{ display: 'contents' }}>
                    <div className="night planned" style={{ bottom: from, height: to - from }} />
                    {to - from > 40 && <div className="dark-for" style={{ bottom: from + 10 }}>Dark for {Math.round(c.duration)} s</div>}
                    {to - from > 46 && (
                      <button
                        type="button" className="cancel wide" aria-label={`Remove this cut from zone ${name}`} style={{ bottom: from + 10 }}
                        onClick={() => void act(api.removeCut(c.id))}
                      >
                        <span><svg viewBox="0 0 20 20" width="16" height="16" aria-hidden="true"><path d="M3 3 17 17M17 3 3 17" stroke="#fff" strokeWidth="2.4" fill="none" /></svg></span>
                      </button>
                    )}
                  </div>
                )
              })}
              {ghost?.z === z && <div className="ghost" style={{ bottom: NOW + ghost.s * PX }}>Plan a cut in {ghost.s} s</div>}
              <svg className="skyline near" aria-hidden="true" viewBox="0 0 300 200" preserveAspectRatio="none"><path d={NEAR[z]} fill={w.power[z] ? '#54586e' : '#010709'} /></svg>
              <div className="hd">
                <div className="zh">Zone {name}</div>
                <div>
                  {on?.manual ? 'Dark until you restore it' : on ? `Dark for ${secs(on.endsIn)} more` : next ? `Dark in ${secs(next.startsIn)}` : 'No cut planned'}
                </div>
              </div>
              <div className="city">
                {w.nodes.filter((n) => n.z === z).map((n) => <House key={n.rank} n={n} data={data} arriving={arriving} lit={lit} setHot={setHot} />)}
              </div>
              <div className="lamppost wide" aria-hidden="true"><div /><div /><div /><div /></div>
            </div>
          )
        })}

        <svg className="wires" aria-hidden="true" viewBox="0 0 300 622" preserveAspectRatio="none">
          <path
            d="M0 372Q50 392 100 372Q150 392 200 372Q250 392 300 372M0 384Q50 410 100 384Q150 410 200 384Q250 410 300 384"
            fill="none" stroke="#06202a" strokeWidth="1.6" vectorEffect="non-scaling-stroke"
          />
        </svg>
        {ZONES.map((name, z) => <div key={name} className="pole" aria-hidden="true" style={{ left: `${(z * 100) / 3}%` }}><div /><div /><div /></div>)}
        <div className="now" aria-hidden="true" />
        <div className={w.pre ? 'leadline' : 'leadline off'} style={{ bottom: NOW + leadY * PX - 1 }}>
          <span>
            <span className="wide">{w.pre ? `Copying starts ${lead} s ahead` : 'Copying ahead is off'}</span>
            <span className="narrow">{w.pre ? `${lead} s ahead` : 'Off'}</span>
          </span>
        </div>
        <Parcels flights={flying} />
      </div>
    </div>
  )
}

// The mouse position in the sky as seconds from now.
function secondsAt(e: MouseEvent<HTMLElement>): number {
  const r = e.currentTarget.getBoundingClientRect()
  return Math.max(1, Math.min(SPAN, Math.round((1 - (e.clientY - r.top) / r.height) * SPAN)))
}

// The slider moves at once; the coordinator is told when it rests, and answers in the next snapshot.
function useLead(saved: number, act: CityProps['act']): [number, (s: number) => void] {
  const [mine, setMine] = useState<number | null>(null)
  const timer = useRef<number | undefined>(undefined)
  useEffect(() => () => window.clearTimeout(timer.current), [])
  const change = (s: number) => {
    setMine(s)
    window.clearTimeout(timer.current)
    const id = window.setTimeout(async () => {
      const ok = await act(api.settings({ lead_s: s }))
      if (timer.current === id) timer.current = window.setTimeout(() => setMine(null), ok ? 1500 : 0)
    }, 250)
    timer.current = id
  }
  return [mine ?? Math.round(saved), change]
}

function House({ n, data, arriving, lit, setHot }: { n: Node; data: Data; arriving: Set<string>; lit: string[] | null; setHot: CityProps['setHot'] }) {
  const { slots, extra } = data.windows[n.rank - 1] ?? { slots: Array<string | null>(ROWS[n.rank - 1] * 3).fill(null), extra: [] }
  const roof = ROOF[n.rank - 1]
  const [paint, side] = PAINT[n.rank - 1]
  return (
    <div className={n.up ? 'house' : 'house off'} style={n.up ? ({ '--paint': paint, '--side': side } as CSSProperties) : undefined}>
      <svg className="roof" aria-hidden="true" viewBox="0 0 160 56" preserveAspectRatio="xMidYMax meet">
        <path d={roof.a} fill="var(--side)" />
        <path d={roof.b} fill="var(--tank)" />
        <path d={roof.l} stroke="var(--tank)" strokeWidth="2.4" fill="none" />
        <path d={roof.c} fill="var(--cloth)" />
      </svg>
      <div className="lip" aria-hidden="true" />
      <div className="front">
        <div className="wins">
          {slots.map((slot, i) => {
            const c = slot && !arriving.has(`${n.rank} ${slot}`) ? slot : null
            const more = i === slots.length - 1 ? extra : []
            const shown = lit && c && [c, ...more].some((x) => lit.includes(x))
            const look = !c ? (n.up ? '' : ' off') : !n.up ? ' out' : !lit ? ' on' : shown ? ' hot' : ' dim'
            return (
              <div
                key={i} className={`w${look}`}
                title={!c ? 'Empty' : more.length ? `Chunk ${c} and ${more.length} more` : `Chunk ${c}, ${size(data.chunks.get(c)?.size ?? 0)}`}
                onMouseEnter={() => setHot(c)} onMouseLeave={() => setHot(null)}
              >
                {c && (more.length ? `+${more.length + 1}` : c.slice(0, 4))}
              </div>
            )
          })}
        </div>
        <div className="shop">
          <div className="awning" aria-hidden="true" />
          <div className="sign"><span className="wide">Node </span>{n.rank}</div>
        </div>
      </div>
    </div>
  )
}

// Copies that travel from roof to roof.
function Parcels({ flights }: { flights: Flight[] }) {
  const [now, setNow] = useState(() => performance.now())
  const moving = flights.length > 0
  useEffect(() => {
    if (!moving) return
    let id = 0
    const step = () => {
      setNow(performance.now())
      id = requestAnimationFrame(step)
    }
    step()
    return () => cancelAnimationFrame(id)
  }, [moving])

  const calm = window.matchMedia('(prefers-reduced-motion: reduce)').matches
  const x = (rank: number) => ((Math.floor((rank - 1) / 2) + (rank % 2 ? 0.26 : 0.74)) / 3) * 100
  const y = (rank: number) => 54 + 8 + 24 + ROWS[rank - 1] * 32 + (ROWS[rank - 1] - 1) * 8
  const air = flights.filter((f) => f.start <= now).map((f) => {
    const p = Math.min(1, (now - f.start) / FLIGHT_MS)
    const q = calm ? 1 : p * p * (3 - 2 * p)
    const [x1, x2, y1, y2] = [x(f.from), x(f.to), y(f.from), y(f.to)]
    const xm = (x1 + x2) / 2
    const ym = Math.max(y1, y2) + 60 + Math.abs(x1 - x2) * 2.6
    const curve = (a: number, b: number, c: number) => (1 - q) * (1 - q) * a + 2 * (1 - q) * q * b + q * q * c
    return { f, left: `${curve(x1, xm, x2)}%`, bottom: curve(y1, ym, y2), d: `M${x1} ${622 - y1}Q${xm} ${622 - ym} ${x2} ${622 - y2}` }
  })
  return (
    <>
      <svg className="wires flights" aria-hidden="true" viewBox="0 0 100 622" preserveAspectRatio="none">
        {air.map(({ f, d }) => (
          <g key={f.key} fill="none">
            <path d={d} stroke="#ffc85a" strokeWidth="7" vectorEffect="non-scaling-stroke" opacity=".16" />
            <path d={d} stroke="#ffe3a3" strokeWidth="2" vectorEffect="non-scaling-stroke" />
          </g>
        ))}
      </svg>
      {air.map(({ f, left, bottom }) => <div key={f.key} className="parcel" aria-hidden="true" style={{ left, bottom }}>{f.chunk.slice(0, 4)}</div>)}
    </>
  )
}

function Street({ w, act }: { w: World; act: CityProps['act'] }) {
  return (
    <section className="nodes" aria-label="Storage nodes">
      <div className="axis wide" />
      <div className="thirds">
        {ZONES.map((name, z) => {
          const on = w.power[z]
          const manual = w.cuts.some((c) => c.z === z && c.state === 'on' && c.manual)
          return (
            <div key={name} className={on ? undefined : 'off'}>
              <div className="road" aria-hidden="true"><div /><div /></div>
              <div className="street">
                <div className="signs">
                  {w.nodes.filter((n) => n.z === z).map((n) => (
                    <div key={n.rank}>
                      <div className="vitals">
                        <span className="narrow">Node {n.rank}<br /></span>
                        <strong className={n.crashed ? 'crashed' : n.up ? undefined : 'dark'}>{n.crashed ? 'Crashed' : n.up ? 'Running' : !on ? 'No power' : w.time ? 'Starting up' : 'No answer'}</strong>
                        <svg aria-hidden="true" viewBox="0 0 100 24" preserveAspectRatio="none">
                          <path d={n.up ? BEAT : FLAT} fill="none" stroke="#2c515c" strokeWidth="2" vectorEffect="non-scaling-stroke" />
                          <path
                            className={n.up ? 'ecg' : undefined} pathLength="100" d={n.up ? BEAT : FLAT} fill="none"
                            stroke={n.up ? '#4fd3b4' : n.crashed ? '#ff8a70' : '#5b7d86'} strokeWidth="2.5" vectorEffect="non-scaling-stroke"
                          />
                        </svg>
                        <span>
                          {n.up ? `Heard ${n.age.toFixed(1)} s ago` : `Silent for ${Math.floor(n.silent)} s`}<br />
                          {plural(n.chunks, 'chunk')}, {n.mb.toFixed(1)} MB
                        </span>
                      </div>
                      <button
                        type="button" className={n.crashed ? 'nite up' : 'nite'} aria-label={`${n.crashed ? 'Restart' : 'Crash'} node ${n.rank}`}
                        onClick={() => void act(n.crashed ? api.restore(n.rank) : api.crash(n.rank))}
                      >
                        {n.crashed ? 'Restart' : 'Crash'}
                      </button>
                    </div>
                  ))}
                </div>
                <button type="button" role="switch" aria-checked={on} className="main" onClick={() => void act(api.zonePower(name, !on))}>
                  <span>
                    <span className="name">Zone {name} mains</span><br />
                    <span className="state">{manual ? 'Off. Flip to restore power' : on ? 'On. Flip to cut the power' : 'Scheduled cut. Flip to end it now'}</span>
                  </span>
                  <span className="lever" aria-hidden="true"><span /></span>
                </button>
              </div>
            </div>
          )
        })}
      </div>
    </section>
  )
}
