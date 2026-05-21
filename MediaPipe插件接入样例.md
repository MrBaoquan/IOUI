# MediaPipe 插件接入样例

版本: v1.0.0  
日期: 2026-04-27  
适用范围: `MediaPipe Pose / Hands / Face`、人体关键点、手势、表情、人体感知类 IOUI 插件  
前置文档: `IOUI通用设备接入约定.md`

配套模板: `MediaPipe插件最小C++骨架.md`

---

## 1. 这份样例解决什么问题

这份文档不再讨论“MediaPipe 该不该走 PluginChannel”，这个结论已经在总规范里确定。

这份样例只回答三件事:

1. MediaPipe 类插件在 IOUI 里推荐暴露哪些 channel。
2. `_capabilities`、`_event`、`_rpc.req/_rpc.res` 建议返回什么 JSON。
3. 宿主第一次接入时，最小可用的对接顺序是什么。

---

## 2. 推荐的插件定位

推荐插件名示例:

- `MediaPipePose`
- `MediaPipeBody`
- `MediaPipeHands`
- `MediaPipeFace`

推荐能力定位:

- 主数据面: `PluginChannel`
- 状态面: `DI`
- 摘要面: `AD`
- 控制面: `_rpc.req/_rpc.res`，必要时再补少量 `DO`

不建议的做法:

- 把完整 landmarks 压成 `AD[0..N]`
- 用 `DO` 承载结构化 JSON 命令
- 不区分“事件”和“连续帧”，全部混在一个 channel

---

## 3. `DeviceInfo` 推荐声明

如果 MediaPipe 插件只对外暴露少量状态和摘要，推荐从保守值开始:

```cpp
IOUI_API DeviceInfo* __stdcall Initialize()
{
    devInfo.InputCount = 8;
    devInfo.OutputCount = 0;
    devInfo.AxisCount = 8;
    return &devInfo;
}
```

推荐约定示例:

- `DI[0] = online`
- `DI[1] = source_ready`
- `DI[2] = tracking_active`
- `DI[3] = primary_target_present`
- `AD[0] = fps_x100`
- `AD[1] = tracked_person_count`
- `AD[2] = primary_pose_confidence_x1000`
- `AD[3] = primary_face_confidence_x1000`

说明:

- `DI/AD` 只放宿主高频轮询时真正会用到的摘要值。
- 主体 landmarks、手势、表情系数等数据不要放在 `AD`。

---

## 4. 推荐 channel 设计

### 4.1 连续帧通道

推荐至少按数据种类拆分，而不是全部走一个总线 channel。

推荐示例:

- `sensor.pose.landmarks`
- `sensor.hands.landmarks`
- `sensor.face.landmarks`
- `sensor.face.blendshapes`
- `sensor.body.mask`
- `sensor.tracking.summary`

建议语义:

- `sensor.pose.landmarks`: 人体骨架关键点流
- `sensor.hands.landmarks`: 双手关键点流
- `sensor.face.landmarks`: 面部关键点流
- `sensor.face.blendshapes`: 表情系数或驱动参数
- `sensor.body.mask`: 身体分割掩码或摘要
- `sensor.tracking.summary`: 每帧目标摘要

### 4.2 保留通道

建议统一支持:

- `_capabilities`
- `_event`
- `_rpc.req`
- `_rpc.res`

其中:

- `_capabilities` 用于宿主自检和能力发现
- `_event` 用于状态变化、故障、进入/离开事件
- `_rpc.req/_rpc.res` 用于配置、开停、快照和查询

---

## 5. `_capabilities` 推荐返回

宿主打开设备后，第一步应先查询 `_capabilities`。

推荐响应示例:

```json
{
  "plugin": "MediaPipeBody",
  "version": 1,
  "rpc": true,
  "event": true,
  "schemaVersion": "2026-04-27",
  "summary": {
    "di": [
      "online",
      "source_ready",
      "tracking_active",
      "primary_target_present"
    ],
    "ad": [
      "fps_x100",
      "tracked_person_count",
      "primary_pose_confidence_x1000",
      "primary_face_confidence_x1000"
    ]
  },
  "channels": [
    {
      "name": "sensor.pose.landmarks",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "stream",
      "rateHintHz": 30,
      "latestOnly": true,
      "schema": "mediapipe.pose.landmarks/v1"
    },
    {
      "name": "sensor.hands.landmarks",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "stream",
      "rateHintHz": 30,
      "latestOnly": true,
      "schema": "mediapipe.hands.landmarks/v1"
    },
    {
      "name": "sensor.face.blendshapes",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "stream",
      "rateHintHz": 30,
      "latestOnly": true,
      "schema": "mediapipe.face.blendshapes/v1"
    },
    {
      "name": "_event",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "event"
    },
    {
      "name": "_rpc.req",
      "direction": "host_to_plugin",
      "contentType": "application/json",
      "mode": "request"
    },
    {
      "name": "_rpc.res",
      "direction": "plugin_to_host",
      "contentType": "application/json",
      "mode": "response"
    }
  ],
  "topics": [
    "mediapipe.start",
    "mediapipe.stop",
    "mediapipe.set_options",
    "mediapipe.snapshot",
    "mediapipe.list_streams",
    "mediapipe.reset"
  ]
}
```

建议字段说明:

- `schemaVersion`: 用来做上层兼容判断
- `latestOnly`: 提示宿主是否应丢弃旧帧只消费最新帧
- `schema`: 标明当前 payload 结构版本
- `topics`: 给调试器、上层工具和宿主 UI 做能力展示

---

## 6. 连续帧 JSON 样例

### 6.1 `sensor.pose.landmarks`

推荐 payload:

```json
{
  "frameId": 18231,
  "timestampMs": 1714204800123,
  "source": "camera0",
  "personId": "p0",
  "trackingState": "tracked",
  "score": 0.982,
  "imageSize": { "width": 1280, "height": 720 },
  "landmarks": [
    {
      "name": "nose",
      "x": 0.512,
      "y": 0.182,
      "z": -0.122,
      "visibility": 0.998
    },
    {
      "name": "left_shoulder",
      "x": 0.441,
      "y": 0.318,
      "z": -0.085,
      "visibility": 0.994
    },
    {
      "name": "right_shoulder",
      "x": 0.583,
      "y": 0.319,
      "z": -0.091,
      "visibility": 0.995
    }
  ]
}
```

约定:

- `frameId` 在单设备实例内递增
- `timestampMs` 使用插件采样时间
- `personId` 在多人场景中必须稳定到可跟踪
- `landmarks` 可以裁剪，但必须在 `schema` 中明确

### 6.2 `sensor.hands.landmarks`

推荐 payload:

```json
{
  "frameId": 18231,
  "timestampMs": 1714204800123,
  "hands": [
    {
      "handedness": "Left",
      "score": 0.973,
      "landmarks": [
        { "name": "wrist", "x": 0.321, "y": 0.642, "z": -0.031 },
        { "name": "index_finger_tip", "x": 0.281, "y": 0.411, "z": -0.072 }
      ]
    }
  ]
}
```

### 6.3 `sensor.face.blendshapes`

推荐 payload:

```json
{
  "frameId": 18231,
  "timestampMs": 1714204800123,
  "faceId": "f0",
  "coefficients": {
    "browDownLeft": 0.031,
    "browDownRight": 0.025,
    "eyeBlinkLeft": 0.112,
    "eyeBlinkRight": 0.108,
    "jawOpen": 0.341,
    "mouthSmileLeft": 0.622,
    "mouthSmileRight": 0.608
  }
}
```

---

## 7. `_event` 推荐事件模型

`_event` 不传连续帧，只传状态变化和稀疏业务事件。

推荐统一事件信封:

```json
{
  "name": "tracking.started",
  "timestampMs": 1714204800456,
  "payload": {
    "source": "camera0",
    "personId": "p0"
  }
}
```

推荐事件名:

- `source.ready`
- `source.lost`
- `tracking.started`
- `tracking.lost`
- `gesture.raised_hand`
- `gesture.wave_detected`
- `pipeline.reconfigured`
- `pipeline.error`

推荐错误事件示例:

```json
{
  "name": "pipeline.error",
  "timestampMs": 1714204800789,
  "payload": {
    "code": "camera_timeout",
    "message": "camera frame timeout",
    "recoverable": true
  }
}
```

---

## 8. `_rpc.req / _rpc.res` 推荐模型

### 8.1 请求信封

```json
{
  "requestId": "req-1001",
  "topic": "mediapipe.set_options",
  "contentType": "application/json",
  "payload": {
    "modelComplexity": 1,
    "smoothLandmarks": true,
    "minTrackingConfidence": 0.6,
    "enableStreams": ["pose", "hands"]
  }
}
```

### 8.2 成功响应

```json
{
  "requestId": "req-1001",
  "ok": true,
  "contentType": "application/json",
  "payload": {
    "applied": true,
    "restartRequired": false
  }
}
```

### 8.3 失败响应

```json
{
  "requestId": "req-1002",
  "ok": false,
  "contentType": "application/json",
  "payload": null,
  "errorCode": "unsupported_topic",
  "errorMessage": "unsupported mediapipe rpc topic"
}
```

### 8.4 推荐 topic 列表

- `mediapipe.start`
- `mediapipe.stop`
- `mediapipe.set_options`
- `mediapipe.snapshot`
- `mediapipe.list_streams`
- `mediapipe.get_stats`
- `mediapipe.reset`

建议语义:

- `mediapipe.start`: 启动采集或处理管线
- `mediapipe.stop`: 停止采集或处理管线
- `mediapipe.set_options`: 更新模型和阈值参数
- `mediapipe.snapshot`: 获取最近一帧摘要或完整快照
- `mediapipe.list_streams`: 返回当前支持的 stream 列表
- `mediapipe.get_stats`: 返回帧率、延迟、丢帧等统计
- `mediapipe.reset`: 复位内部状态机

---

## 9. 宿主对接最小顺序

无论是 C++ 宿主还是 C# 宿主，建议按以下顺序对接:

1. `OpenDevice()` 打开插件实例。
2. 调 `QueryPluginCapabilities(...)` 或原始 `_capabilities` 查询。
3. 绑定 `_event`。
4. 绑定需要的连续帧 channel，例如 `sensor.pose.landmarks`。
5. 通过 `_rpc.req` 下发 `mediapipe.start` 或 `mediapipe.set_options`。
6. 只把 `DI/AD` 当摘要轮询面，不要把它当主数据面。

---

## 10. 线程与频率建议

MediaPipe 类插件通常是中高频数据源，推荐直接把限频策略写进实现约定。

建议:

- 连续帧 channel 支持 `latestOnly`
- 不要求宿主消费每一帧历史数据
- `_event` 与连续帧分离
- RPC 处理线程不要阻塞采集线程
- 如果需要重配置，优先走 `mediapipe.set_options`，而不是强制重开设备

---

## 11. 一句话落地原则

MediaPipe 接入 IOUI 时，`DI/AD` 只负责摘要和状态，完整感知结果一律作为 `PluginChannel` 的结构化 payload 对外输出；能力发现走 `_capabilities`，状态变化走 `_event`，控制与查询走 `_rpc.req/_rpc.res`。
