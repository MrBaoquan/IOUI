# SimulatorWeb

Web-first frontend source for the IOUI Simulator.

## Stack

- Vue 3
- TypeScript
- Vite
- Pinia
- three.js (动感平台三维视图，按需懒加载)
- Tauri 2 shell scaffold for Windows / Android packaging

## Scripts

- `npm install`
- `npm run dev`
- `npm run build`
- `npm test`（vitest）

Build output is written directly to `../Config/Simulator/web/`.

> **Deploy path matters.** The plugin serves static files from `<plugin runtime root>/Config/Simulator/web/`, and `config.ini` from `<plugin runtime root>/Config/Simulator/`. On Windows the plugin treats the **host exe directory** as its runtime root (see `IODevice/Source/Private/RawIO/ExternalIO.cpp`, `#if !IODEVICE_PLATFORM_WINDOWS`), while the plugin DLL lives in `<host dir>/ExternalLibraries/`. So after `npm run build` you must also copy `IOUI/Config/Simulator` into the host's `Config/Simulator` (or `ExternalLibraries/Config/Simulator` for the internal build layout). Use the repo helper instead of copying by hand:
>
> ```bat
> rem run from the IOUI root: <platform> <config> <plugin dir>
> IOUIENV.bat Win64 Debug Simulator
> ```
>
> It builds this frontend (when `node_modules` exists) and runs `Simulator/Source/release.cmd`, which copies the DLL and `Config/Simulator` to the correct runtime location.

### Notes (Debug vs Release)

- **Debug**: `release.cmd` copies to `<IOUI_SRC_PATH>ExternalLibraries\Config\Simulator\` (i.e. `IOUI/Binaries/<Platform>/Debug/ExternalLibraries/Config/Simulator/`), and the DLL goes to that same `ExternalLibraries/`.
- **Release**: it copies to `<IOUI_DST_PATH>Config\Simulator\` (i.e. `IOUI/<VERSION>/IOToolkit/binaries/<Platform>/Config/Simulator/`), with the DLL in `ExternalLibraries/`.
- **Two different read paths — do not confuse them.** Under the internal Debug layout the plugin DLL is loaded from `<host dir>/ExternalLibraries/`, but `config.ini` and static files are read from `<host dir>/Config/Simulator/`. So "DLL in ExternalLibraries, data in Config". For a Release/delivery host they live in one tree. (Observed with an IOStudio Debug host: served files came from `<host>/Config/Simulator/web/`, while the DLL sits in `<host>/ExternalLibraries/`.)
- **Manual check without the helper**: run `npm run build`, then copy `IOUI/Config/Simulator/` to `<host dir>/Config/Simulator/`. Copying to `ExternalLibraries/Config/Simulator/` alone has no effect.
- **Verify the served bundle**: open `http://127.0.0.1:<web_port>/`, and in DevTools → Network compare `assets/index-<hash>.js` with the reference inside `Config/Simulator/web/index.html`.
- **Transport indicator**: the status shows `实时` (WebSocket), `事件流` (SSE) or `轮询` (HTTP polling). A healthy session stays on `实时`.

## Source Layout

- `src/motionChannels.ts` — 动感平台通道语义、三维视图轴序/符号约定、行程上限的**兜底默认值**
- `src/motionConfig.ts` — `capabilities → 强类型三维视图配置`（行程/轴序/比例尺/机构几何/驱动源），纯函数、防御式解析
- `src/rules.ts` — 联动规则的纯逻辑（条件判断与目标值），供 App 复用与单测
- `src/motion3d/` — 三维视图：`types.ts`（数据契约，不引 three）、`motionTarget.ts`（快照 → 目标态）、
  `rodKinematics.ts`（电缸杆件解算，纯函数）、`platformScene.ts`（three.js 场景，动态导入）
- `src/components/MotionPlatformView.vue` — 三维视图组件，挂载时动态 `import()` three.js 场景
- `src/__tests__/` — vitest：配置解析、目标态映射、联动规则、Store 乐观写入

three.js 与 litegraph 一样按 `manualChunks` 独立分包，只有切到动感平台面板才加载，不进首屏包。

## 动感平台三维视图约定

- 行程、轴序、比例尺、机构几何由插件 capabilities 的 `motion` 块下发；前端常量仅为兜底
- 机构链：`carrier`（轨道）→ `cylinders`（4 电缸，heave/pitch/roll）→ `turntable`（yaw + angle）→ `slide`（surge/sway），yaw/angle 不影响杆长
- `pose_source=command` 时姿态取 `DO` 指令，`=feedback` 时取 `AD[0..5]` 实际反馈

## Runtime Channels

- Preferred: WebSocket `/api/instances/{index}/ws`
- Fallback: SSE `/api/instances/{index}/events`
- Final fallback: HTTP polling

Any downgrade periodically retries WebSocket and **auto-upgrades back**, so the page recovers by itself after a host restart instead of staying on low-rate polling until a manual refresh.

The web version remains the source of truth. Windows and Android shells are thin Tauri wrappers around the same frontend.

## 动感平台三维视图

动感平台面板包含一个 three.js 三维视图，用程序化几何体拼出载具（导轨 / 底座 / 四根电缸 / 动平台 / 座椅 / 压杆 / 舱门），用于观察姿态与机构动作。

- **姿态**取 `DO[1..6]`（角度/位移）与 `DO[7]`（转台角度），即宿主下发的指令；`pose_source=feedback` 时改取 `AD` 实际反馈
- **机构**取 `AD[16]` / `AD[18]` / `AD[22]`，即插件状态机推进出的过程量
- 只读，不回写任何通道
- 渲染侧做指数阻尼（时间常数 90ms），同时吃掉 20Hz 快照间隔与 `DO` 的 1° 整数量化
- 超出配置行程的姿态被钳制显示并提示；`DO` 实际值不受影响
- WebGL 不可用时显示降级提示，不影响面板其余部分

轴序、正方向与行程上限见 `../Config/Simulator/README.md`「三维视图约定」；运行时值来自 capabilities（`src/motionConfig.ts` 解析），前端常量仅作兜底。
