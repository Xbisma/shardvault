import type { Link } from '../useSnapshot'

export function ConnectionBanner({ link }: { link: Link }) {
  if (link === 'ok') return null
  const text =
    link === 'connecting'
      ? 'Connecting to the API...'
      : link === 'coordinator_down'
        ? 'The API is running but the coordinator is not reachable. Start the cluster with --bridge (scripts\\start_dashboard.ps1).'
        : 'The API is not reachable. Start it with: python -m uvicorn app.main:app --port 8000 (in dashboard\\backend).'
  return <div className={`banner ${link === 'connecting' ? 'info' : 'bad'}`}>{text}</div>
}
