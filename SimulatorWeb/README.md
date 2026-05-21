# SimulatorWeb

Web-first frontend source for the IOUI Simulator.

## Stack

- Vue 3
- TypeScript
- Vite
- Pinia
- Tauri 2 shell scaffold for Windows / Android packaging

## Scripts

- `npm install`
- `npm run dev`
- `npm run build`

Build output is written directly to `../Config/Simulator/web/`, which is the static directory served by the `Simulator` plugin.

## Runtime Channels

- Preferred: WebSocket `/api/instances/{index}/ws`
- Fallback: SSE `/api/instances/{index}/events`
- Final fallback: HTTP polling

The web version remains the source of truth. Windows and Android shells are thin Tauri wrappers around the same frontend.
