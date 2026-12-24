import type { ChunkInfo, EventRec, FileInfo, Snapshot } from './types'

const BASE = '/api'

export class ApiError extends Error {
  status: number
  constructor(message: string, status: number) {
    super(message)
    this.status = status
  }
}

// FastAPI sends {"detail": "text"} or, for invalid input, {"detail": [{"loc": [...], "msg": "..."}]}.
function detailText(body: unknown, fallback: string): string {
  const d = (body as { detail?: unknown } | null)?.detail
  if (typeof d === 'string') return d
  if (Array.isArray(d)) {
    return d
      .map((x: { loc?: unknown[]; msg?: string }) => `${(x.loc ?? []).slice(1).join('.')}: ${x.msg ?? ''}`.trim())
      .join('; ')
  }
  return fallback
}

async function request<T>(path: string, init?: RequestInit): Promise<T> {
  let res: Response
  try {
    res = await fetch(BASE + path, init)
  } catch {
    throw new ApiError('the API is not reachable (is uvicorn running on port 8000?)', 0)
  }
  const body = await res.json().catch(() => null)
  if (!res.ok) throw new ApiError(detailText(body, `${res.status} ${res.statusText}`), res.status)
  return body as T
}

const json = (method: string, data?: unknown): RequestInit => ({
  method,
  headers: { 'Content-Type': 'application/json' },
  body: data === undefined ? undefined : JSON.stringify(data),
})

export const api = {
  snapshot: (signal?: AbortSignal) => request<Snapshot>('/snapshot', { signal }),
  events: (since: number, signal?: AbortSignal) =>
    request<{ events: EventRec[] }>(`/events?since=${since}`, { signal }),
  files: (signal?: AbortSignal) => request<{ files: FileInfo[]; chunk_map: ChunkInfo[] }>('/files', { signal }),
  deleteFile: (name: string) => request<{ chunks_freed: number }>(`/files/${encodeURIComponent(name)}`, { method: 'DELETE' }),
  downloadUrl: (name: string) => `${BASE}/files/${encodeURIComponent(name)}`,
  crash: (rank: number) => request<unknown>(`/nodes/${rank}/crash`, { method: 'POST' }),
  restore: (rank: number) => request<unknown>(`/nodes/${rank}/restore`, { method: 'POST' }),
  addCut: (body: { zone: string; in_s?: number; at?: string; duration_s: number }) =>
    request<{ cut_id: number; warning?: string }>('/power-cuts', json('POST', body)),
  removeCut: (id: number) => request<unknown>(`/power-cuts/${id}`, { method: 'DELETE' }),
  zonePower: (zone: string, on: boolean) => request<{ warning?: string }>(`/zones/${zone}/power`, json('POST', { on })),
  settings: (body: { precopy?: boolean; lead_s?: number }) => request<unknown>('/settings', json('PUT', body)),
}

// Upload with a progress callback (fetch cannot report upload progress). `onProgress` gets 0..1;
// when it reaches 1 the file is at the API and the coordinator is still storing it.
export function uploadFile(file: File, onProgress: (fraction: number) => void): Promise<{ chunks: number; seconds: number; mb_per_s: number }> {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest()
    xhr.open('POST', BASE + '/files')
    xhr.upload.onprogress = (e) => e.lengthComputable && onProgress(e.loaded / e.total)
    xhr.onerror = () => reject(new ApiError('the API is not reachable (is uvicorn running on port 8000?)', 0))
    xhr.onload = () => {
      let body: unknown = null
      try {
        body = JSON.parse(xhr.responseText)
      } catch {
        /* not JSON */
      }
      if (xhr.status >= 200 && xhr.status < 300) resolve(body as { chunks: number; seconds: number; mb_per_s: number })
      else reject(new ApiError(detailText(body, `${xhr.status} ${xhr.statusText}`), xhr.status))
    }
    const form = new FormData()
    form.append('file', file)
    xhr.send(form)
  })
}
