# CZUR Open SDK 指令通道说明

[English version](./COMMAND_CHANNEL_FLOW.md)

## 概述

本文档描述 `sdk_open` 当前已经实现的 command WebSocket 建连与通信逻辑。

核心规则：

- 先建立指令 WebSocket
- WebSocket 握手本身保持匿名
- 长效 API Key 通过 `auth.create_session` 发送给服务端
- 服务端把返回的 `session_token` 绑定到当前指令连接
- 后续业务请求不再重复携带鉴权字段
- 离线 API Key 可通过 `auth.activate_offline` 在本机解封
- `capture.take`、`image.process`、`image.process_page`、`image.apply_color_mode`、`file.convert` 带 quota 控制

默认地址：

- `ws://127.0.0.1:17090`
  - 保留的明文 command channel
- `wss://127.0.0.1:18090`
  - `SDK_TLS_ENABLED=1` 时额外提供的 TLS command channel

## 建连模型

客户端先建立指令通道：

```text
ws://127.0.0.1:17090
```

启用 TLS 时，客户端可改连：

```text
wss://127.0.0.1:18090
```

连接建立后：

- `system.*` 可直接调用
- `auth.create_session` 校验 API Key 并签发连接绑定的 `session_token`
- `auth.get_context` 返回当前 `auth_context`
- `auth_context.region` 和管理接口 `/api/auth` 的 `sessions[].region` 透出 API Key 已解析区域（`cn` / `global`，或旧 Key 未声明区域时的 `default`），创建、刷新和查询会话时保留。旧 API Key 的 payload 缺少区域时由 codec 返回 `default`；旧 session token 或未提供区域的 Provider 返回空串，界面显示未设置，不按语言、IP 或设备推断区域。该字段仅供展示，不改变授权判断或服务地址。
- `auth.activate_offline` 可把一个离线 API Key 从受限状态升级为本机解封状态
- `auth.refresh_session` 用于轮换会话 token
- 业务方法默认复用当前连接绑定的会话

## 请求模型

统一请求结构：

```json
{
  "request_id": "req-001",
  "method": "auth.create_session",
  "params": {
    "token": "sk-sq-v1-xxxx"
  },
  "client": {
    "source": "demo-site",
    "protocol_version": "2.0.0",
    "trace_id": "trc-001"
  }
}
```

说明：

- `request_id` 是唯一公开请求标识
- `method` 是方法名
- `params` 是方法参数
- `client` 是可选的来源与 tracing 信息
- 请求体不再携带 `auth.session_key` 或 `auth.session_token`

## 响应模型

统一响应结构：

```json
{
  "request_id": "req-001",
  "code": 0,
  "message": "ok",
  "data": {},
  "ts": 1710000000
}
```

### `device.open` 的设备唯一 SN

成功打开设备且通过设备指令读取到有效唯一 SN 时，响应 `data` 额外包含可选字符串字段 `device_sn`。
它不是 UVC 枚举/连接时的 SN，也不是 `device_id`；不会使用这些标识或历史缓存作为兜底。
不支持读取、读取失败或结果无效时，省略 `device_sn`（不返回空字符串或 `null`），不影响原有打开结果。
`device.list` 和 `device.get` 不返回此字段，客户端应允许该字段缺失。

以下为 `data` 的局部示例，SN 仅为示意，其余响应字段保持不变：

```json
{
  "device_id": "04fc:6333:01.00.00:b1d6",
  "opened": true,
  "device_sn": "AM3300123456789A"
}
```

### `device.switchTrueColorMode`

`device.list`、`device.get`、`device.open` 返回的 `features.true_color_mode` 表示机型是否支持真彩切换，不表示当前开关状态。该值读取当前机型配置的 `TrueColorMode`；配置缺失或为 `false` 时返回 `false`。现有 `features.image_transfer_protocol` 保持不变。SDK 不额外执行客户端的固件版本探测。

| 参数 | 类型 | 说明 |
| --- | --- | --- |
| `device_id` | string | 必填非空设备 ID。 |
| `enabled` | boolean | 必填；`true` 设置为照片模式（真彩开），`false` 设置为文档模式（真彩关）。缺失或类型错误均返回 `1002 InvalidParams`，不会默认关闭。 |

- 要求有效绑定会话、对应 capability 和设备授权范围；不消耗采集或图像处理额度。
- 先调用 `device.open`。预览中可以切换，不会主动停止或重启视频流；正在拍照采集时返回 `1201 DeviceBusy`。
- 成功返回 `data.device_id`、`data.enabled` 和 `data.applied=true`。`enabled` 是成功提交的目标值，`applied` 表示底层指令返回成功，不代表从硬件回读了当前状态。
- 设置仅即时生效；SDK 不持久化、不在重新打开设备时恢复，也不修改机型能力标记。此方法与图像后处理的 `color_mode` / `image.apply_color_mode` 无关。

| 错误码 | 含义 |
| --- | --- |
| `1002 InvalidParams` | 必填参数缺失、为空或类型错误。 |
| `1105 DeviceNotInAuthScope` | 设备不在当前会话授权范围。 |
| `1200 DeviceNotFound` | 设备不存在。 |
| `1201 DeviceBusy` | 设备正在拍照采集。 |
| `1203 DeviceNotOpen` | 设备尚未打开。 |
| `1204 DeviceModelUnsupported` | 机型配置未声明支持真彩切换。 |
| `1901 ProviderNotReady` | Provider 或私有调用入口尚未就绪。 |
| `1902 ProviderCallFailed` | 底层真彩切换指令失败。 |

请求示例（先完成授权并打开支持该能力的设备；设备 ID 仅为示意）：

```json
{
  "request_id": "req-true-color-001",
  "method": "device.switchTrueColorMode",
  "params": {
    "device_id": "mock-device-01",
    "enabled": true
  }
}
```

成功响应示例：

```json
{
  "request_id": "req-true-color-001",
  "code": 0,
  "message": "ok",
  "data": {
    "device_id": "mock-device-01",
    "enabled": true,
    "applied": true
  },
  "ts": 1710000000
}
```

## 事件模型

服务端主动事件与请求响应分离：

```json
{
  "event": "video.ready",
  "code": 0,
  "message": "ok",
  "payload": {
    "stream_id": "stream-001"
  },
  "ts": 1710000001
}
```

## 授权流程

### 1. 建立指令通道

客户端连接 command WebSocket，不在握手 URL 中塞 API Key。

### 2. 使用 API Key 创建连接绑定会话

```json
{
  "request_id": "req-auth-001",
  "method": "auth.create_session",
  "params": {
    "token": "sk-sq-v1-xxxx"
  }
}
```

成功响应示例：

```json
{
  "request_id": "req-auth-001",
  "code": 0,
  "message": "ok",
  "data": {
    "session_token": "ss-v1-xxxx",
    "expires_in": 7200,
    "auth_context": {
      "is_valid": true,
      "account_type": "trial",
      "account_type_code": 4,
      "licensed_account_type": "svip",
      "licensed_account_type_code": 1,
      "auth_scene": "plugin",
      "license_mode": "offline_api_key",
      "region": "cn",
      "host_auth_mode": "activation_required",
      "entitlement_state": "offline_trial",
      "commercial_authorized": false,
      "machine_code": "MC-xxxx",
      "device_scope": [
        { "vid": 4660, "pid": 22136 }
      ],
      "capabilities": [
        "system.ping",
        "system.info",
        "system.capabilities",
        "auth.create_session",
        "auth.get_context",
        "auth.refresh_session",
        "auth.activate_offline",
        "auth.destroy_session",
        "capture.take",
        "image.process",
        "image.process_page",
        "image.apply_color_mode",
        "file.convert"
      ],
      "quota_buckets": [
        {
          "bucket": "capture",
          "methods": ["capture.take"],
          "limit": 5,
          "remaining": 5,
          "enforcement": "local_quota"
        }
      ]
    }
  },
  "ts": 1710000002
}
```

### 3. 读取当前会话上下文

```json
{
  "request_id": "req-auth-ctx-001",
  "method": "auth.get_context",
  "params": {}
}
```

### 4. 在本机解封离线 API Key

只有离线 API Key 需要这一步。客户端先走私有授权流程拿到与当前机器码对应的授权码，然后调用：

```json
{
  "request_id": "req-auth-offline-001",
  "method": "auth.activate_offline",
  "params": {
    "auth_code": "CZUR-xxxx"
  }
}
```

成功后：

- `auth_context.entitlement_state` 会从 `offline_trial` 或 `offline_limited` 切到 `offline_unlocked`
- 服务端会立即返回新的 `session_token`
- `capture.take`、图像处理类方法、`file.convert` 的本地 quota 限制停止生效

### 5. 调用业务方法

业务请求不再重复传 session：

```json
{
  "request_id": "req-capture-001",
  "method": "capture.take",
  "params": {
    "device_id": "device-001"
  }
}
```

运行时会依次校验：

- 当前连接是否已绑定合法会话
- 当前 capability 是否允许
- 设备 scope 是否允许
- `capture.take`、图像处理类方法、`file.convert` 是否还能继续消费 quota

纸张处理扩展参数在采集方法中通过 `params.profile.capture` 传递，在 `image.process` 或 `image.process_page` 中通过顶层 `params.single_page` / `params.curved_book` 传递。单页模式支持：

- `single_page.crop_border.enabled/width/height`：裁边开关与裁边参数，`width/height` 范围为 `-100..100`。
- `single_page.id_card_round_corner`：证件圆角留白。
- `single_page.auto_rotate`：页面自动转正。
- `single_page.smart_black_edge_optimize`：智能优化黑边，默认开启。
- `single_page.multi_target_paging`：多目标自动分页，可输出多页资产。
- `single_page.realtime_detect_rects`：仅采集/视频流生效。视频流是否返回实时识别框；关闭后后端不在每帧做目标检测。

曲面书籍模式支持：

- `curved_book.remove_finger.enabled`：清除手指开关。
- `curved_book.remove_finger.finger_type`：`with_sleeve` 或 `without_sleeve`。
- `curved_book.smart_paging`：是否左右分页；关闭时输出整张展平图。
- `curved_book.crop_border.enabled/width/height`：裁边开关与裁边参数。
- `curved_book.auto_complete`：页面自动补全。
- `curved_book.auto_deskew`：展平分页后逐页校正文字行倾斜。默认 `true`，开启 `smart_paging` 时生效。

独立 `image.process` 的曲面书籍处理只使用基于边缘的展平。激光线展平仅在采集流中对支持激光线的设备生效，因为它依赖设备激光标定数据，以及和原图同时采集得到的激光图。

`video.set_profile` 可以运行时更新 `single_page.realtime_detect_rects` 和 `single_page.multi_target_paging`，无需重开视频流。

`image.process` 作为兼容接口保留，仍然在一次调用里串联纸张处理、色彩模式和格式转换。新接入建议使用拆分后的接口：

- `image.process_page`：只执行页面/纸张处理，并保持源图片格式。
- `image.apply_color_mode`：只执行色彩模式处理，并保持源图片格式。
- `file.convert`：执行图片输入的文件转换，包括 JPG/PNG/TIFF 图片格式转换，以及图片生成 PDF/OFD/TIFF 文档。

兼容 `image.process` 示例：

```json
{
  "request_id": "req-image-001",
  "method": "image.process",
  "params": {
    "input_upload_id": "img-1760000000-1",
    "output_dir": "/tmp/sdk-demo",
    "page_processing": "single_page",
    "color_mode": "auto_optimize",
    "output_format": "jpg",
    "single_page": {
      "crop_border": { "enabled": false, "width": 0, "height": 0 },
      "auto_rotate": true,
      "smart_black_edge_optimize": true,
      "multi_target_paging": false
    }
  }
}
```

拆分后的纸张处理示例：

```json
{
  "request_id": "req-page-001",
  "method": "image.process_page",
  "params": {
    "input_upload_id": "img-1760000000-1",
    "page_processing": "single_page",
    "single_page": {
      "crop_border": { "enabled": false, "width": 0, "height": 0 },
      "auto_rotate": true
    }
  }
}
```

拆分后的色彩模式示例：

```json
{
  "request_id": "req-color-001",
  "method": "image.apply_color_mode",
  "params": {
    "input_upload_id": "img-1760000000-1",
    "color_mode": "grayscale"
  }
}
```

图片和文档转换归属 `file.convert`。旧版 flat 参数继续兼容：

```json
{
  "request_id": "req-convert-001",
  "method": "file.convert",
  "params": {
    "input_upload_id": "img-1760000000-1",
    "output_format": "png"
  }
}
```

推荐使用结构化参数传入单张或多张上传图片，也可以传入一个已上传的 PDF/OFD/TIFF 文档：

```json
{
  "request_id": "req-convert-002",
  "method": "file.convert",
  "params": {
    "source": {
      "type": "images",
      "input_upload_ids": ["img-1760000000-1", "img-1760000000-2"]
    },
    "target": {
      "type": "pdf",
      "path": "/tmp/sdk-demo/converted.pdf"
    },
    "options": {
      "export_type": "multi-page",
      "quality": 90,
      "tiff_color": "color",
      "tiff_compression": "lzw"
    }
  }
}
```

目标格式支持 `jpg`、`jpeg`、`png`、`tiff`、`pdf`、`ofd`。JPG/PNG 目标是逐页/逐图输出；PDF/OFD/TIFF 目标既可以多页合一，也可以逐页/逐图输出。`export_type: "single-page"` 会把输出写到 `target.dir`，响应返回 `output_paths`。

`system.info` 的 `software.platform` 返回服务运行平台（`harmony`、`windows`、`macos` 或 `linux`）。文件转换 Demo 在鸿蒙服务上默认将输出路径和目录留空，由 SDK 写入应用沙箱任务资产目录；桌面服务沿用原有默认路径。平台判断依据服务响应，与访问 Demo 的浏览器系统无关。手动指定的路径仍按请求使用，必须是服务进程可写的路径。

`file.convert` 会把输入统一视为有序页集合。图片输入是一图一页；PDF/OFD/TIFF 输入可以通过 `source.pages` 选择页码，页码从 1 开始，支持 `"all"` 或 `"1,3-5"`。

| 输入 | 目标 | `export_type` | 行为 |
| --- | --- | --- | --- |
| 单张或多张图片 | `pdf` / `ofd` / `tiff` | `multi-page` | 合成为一个多页文件 |
| 单张或多张图片 | `jpg` / `png` / `tiff` / `pdf` / `ofd` | `single-page` | 每张图片输出一个文件 |
| PDF/OFD/TIFF 文档 | `jpg` / `png` / `tiff` | `single-page` | 每个选中页渲染为一个图片/TIFF 文件 |
| PDF/OFD/TIFF 文档 | `pdf` / `ofd` / `tiff` | `single-page` | 每个选中页输出一个单页文档 |
| PDF/OFD/TIFF 文档 | `pdf` / `ofd` / `tiff` | `multi-page` | 选中页合成为一个目标文档 |

JPG/PNG 目标只支持 `export_type: "single-page"`。PDF/OFD/TIFF 文档来源本轮每次请求只接受一个输入文档。跨文档格式转换按页面视觉结果转换，不承诺保留文本、矢量和语义结构。

`file.convert.options.quality` 继续使用现有整数参数，不新增对外压缩参数。它用于控制转换输出的图片/JPEG 质量；当目标为 PDF/OFD/TIFF 或图片格式时，SDK 会在生成目标页图像或嵌入图片层前按该质量参数处理输出图像。

文档拆分页示例：

```json
{
  "request_id": "req-convert-003",
  "method": "file.convert",
  "params": {
    "source": {
      "type": "pdf",
      "input_upload_id": "img-1760000000-3",
      "pages": "1,3-5"
    },
    "target": {
      "type": "png",
      "dir": "/tmp/sdk-demo/pages"
    },
    "options": {
      "export_type": "single-page",
      "quality": 90,
      "render_dpi": 144
    }
  }
}
```

Demo 站点通过资源服务的 `POST /api/uploads/files` 上传浏览器选择的本地文件，默认地址为 `http://127.0.0.1:17082`。启用 TLS 后，外部 HTTPS 调用方可使用 `https://127.0.0.1:18082`。请求使用 multipart form-data，字段名为 `file`，并携带 `Authorization: Bearer <session_token>`。响应会返回 `upload_id` 和原始 asset。图像处理类方法可以使用图片 upload id；`file.convert` 可以使用图片、PDF、OFD 或 TIFF 的 upload id。

`selected_area` 模式下，前端把换算后的区域点传入 `params.selected_area.points`，并通过 `params.selected_area.source.width/height` 传入坐标基准尺寸。后端会再按实际输入图片尺寸缩放坐标后裁剪。响应里 `output_path` 指向第一页，`outputs[]` 返回单页或多页结果。

OCR 与识别方法：

- `ocr.extract_text`：对单张图片做轻量 OCR，返回文字块和图片坐标系下的矩形。可选的 `language` 参数用于选择 CZOCR 识别语言。
- `ocr.recognize`：提交异步 OCR 导出任务。支持 `input_upload_ids` 或 `input_files`、可选 `output_path` 或 `output_dir`、`format`、`language`，以及 `encoding`、`paperSize`、`exportType`、`ocrPreference`、`quality`、`exportFormat` 等导出参数。同一任务的所有输入图片使用一种语言。导出格式支持 `txt`、`pdf`、`docx`、`xlsx`、`ofd`、`json`。其中 `quality` 继续作为现有公开参数使用；在 Linux 版 PDF/OFD OCR 导出中，它控制双层 PDF/OFD 图片层的导出压缩质量。OCR 识别阶段仍使用原始上传/输入图片，不会先压缩后识别，避免降低识别率。
- `ocr.get`：查询 OCR 任务状态。
- `ocr.cancel`：请求取消 OCR 任务。
- `recognition.barcode_detect`：对静态图片做条码/二维码识别。实时条码识别归属采集/视频流，不由该方法启动。

两个 OCR 方法都通过 `params.language` 接收一个 CZOCR 语言代码。省略该字段等同于 `"auto"`。`auto` 保持当前引擎默认值，现阶段实际使用简体中文（`ch`）模型，不承诺真正的全语种自动检测。显式传空值、非字符串、未知代码或当前暂缓上线的代码时返回 `InvalidParams`，不会静默回退。

支持的代码为：`auto`、`ch`、`hu`、`en`、`rs_latin`、`fr`、`id`、`de`、`oc`、`japan`、`is`、`korean`、`lt`、`chinese_cht`、`mi`、`af`、`ms`、`it`、`nl`、`es`、`no`、`bs`、`pl`、`pt`、`sk`、`cs`、`sl`、`cy`、`sq`、`da`、`sv`、`et`、`sw`、`ga`、`tl`、`hr`、`tr`、`uz`、`la`、`ru`、`be`、`uk`、`th`、`el`、`ku`、`lv`、`mt`、`ro`、`fi`、`eu`、`gl`、`lb`、`rm`、`ca`、`qu`、`te`、`rs_cyrillic`、`bg`、`mn`、`ady`、`kbd`、`av`、`inh`、`ce`、`lki`、`lez`、`kk`、`ky`、`tg`、`mk`、`tt`、`ba`、`udm`、`kv`、`bua`、`xal`、`tyv`、`sah`、`kaa`、`ar`、`hi`、`mr`、`ne`、`bh`、`mai`、`bho`、`mah`、`new`、`gom`、`ta`。

OCR 文字块提取示例：

```json
{
  "request_id": "req-ocr-text-001",
  "method": "ocr.extract_text",
  "params": {
    "input_upload_id": "img-1760000000-1",
    "language": "en"
  }
}
```

OCR 导出示例：

```json
{
  "request_id": "req-ocr-001",
  "method": "ocr.recognize",
  "params": {
    "input_upload_ids": ["img-1760000000-1", "img-1760000000-2"],
    "output_path": "/tmp/demo.txt",
    "format": "txt",
    "language": "en",
    "exportType": "multi-page",
    "encoding": "utf-8",
    "quality": 90
  }
}
```

如果 `multi-page` 不传 `output_path`，SDK 会在自己的任务资产目录生成结果文件，并在 `data.task.assets[].download_url` 返回可下载地址。客户端可下载到本地用户选择的最终路径。

如果需要一张图片导出一个文件，传 `exportType: "single-page"` 和 `output_dir`。响应会返回 `data.output_paths`、`data.task.output_paths` 和可下载 assets。

OCR 任务查询/取消示例：

```json
{ "request_id": "req-ocr-get-001", "method": "ocr.get", "params": { "task_id": "ocr-1" } }
{ "request_id": "req-ocr-cancel-001", "method": "ocr.cancel", "params": { "task_id": "ocr-1" } }
```

条码识别示例：

不传 `formats` 或传空数组时，默认识别 QR、Data Matrix、PDF417、Aztec、MaxiCode、
Code39、Code93、Code128、Codabar、ITF、EAN8/13、UPCA/E、RSS14 与 RSS Expanded。
传入 `formats` 时仅识别选中的码制；例如 `["datamatrix"]`，也接受现有的
`data_matrix`、`qr_code`、`code_128` 等别名及大小写变体。`detect_type` 仍作为旧参数别名。
`upc_ean_extension` 需与 EAN/UPC 主码制组合使用，不能独立识别。

静态识别使用客户端与 SDK 共用的公共模块，保留原始分辨率并执行有限的二值化增强。
Windows/macOS 使用 ZXing-C++ 3.1.1，每轮读取多个码；Linux 保留现有旧引擎，
每轮单码，增加旋转、反色及二值化重试，再合并各轮结果。Linux 不保证完整多码覆盖，
也不保证复杂样图的 20/20 检出率，不要求升级现有 Ubuntu 镜像或编译器。
响应的 `detected` 表示是否至少检测到一个码，`count` 等于 `barcodes` 数组长度。
每项保留原有的 `format` 数值和 `format_name`，`text` 为解码文本，`points` 为原图坐标（新版为四角，Linux 旧引擎保留原生点集，部分一维码为两个点）。
结果按从上到下、同一行从左到右排列；不同位置的相同内容保留为多个码。
低对比度大图的增强识别需要更多处理时间。实时视频识别仍使用原有采集链路。

```json
{
  "request_id": "req-barcode-001",
  "method": "recognition.barcode_detect",
  "params": {
    "input_upload_id": "img-1760000000-1"
  }
}
```

### 6. 刷新或销毁会话

支持的方法：

- `auth.refresh_session`
- `auth.destroy_session`

## 离线与在线 API Key

### 离线 API Key

- `license_mode` 为 `offline_api_key`
- 有兼容成者设备时可直接进入 `offline_unlocked`，不需要 Host 授权码；没有该设备时，`host_auth_mode=activation_required` 默认状态为 `offline_trial`，旧模式未要求 Host 激活时为 `offline_limited`
- 当前机器码会通过 `auth_context.machine_code` 返回
- `commercial_authorized` 会原样透出到 `auth_context`，但不阻断离线 Host 激活
- 未被成者设备自动正式化且 Host 未激活前，`capture.take`、图像处理类方法、`file.convert` 走本地 quota 限制
- `auth.activate_offline` 提交有效 Host 授权码后状态切为 `offline_unlocked`；已自动正式化时仍可调用以持久化 Host 授权

### 在线 API Key

- `license_mode` 为 `online_api_key`
- 创建会话时会调用配置的 HTTP 授权服务
- `commercialAuthorized=false` 或字段缺失且没有兼容成者设备时会进入 `online_trial`；商业授权成功后进入 `online_validated`
- 普通成者设备可本地自动正式化 VIP/SVIP；配置 `SpecialAuthorization=true` 的成者设备还可自动正式化 SVIP+。自动正式化不改写 `commercial_authorized` 的商务授权事实
- `capture.take`、图像处理类方法、`file.convert` 每次调用前都会走远端 quota 校验
- 当前实现直接支持 `http://...` 在线授权地址

## 访问规则

- `system.*` 可匿名调用
- `auth.create_session` 可匿名调用
- `auth.get_context`、`auth.refresh_session`、`auth.activate_offline`、`auth.destroy_session` 需要当前连接已有合法会话

## 设备范围规则

- `device_scope` 为空表示不限制业务设备。
- `device_scope` 非空时，`device.list` 仅返回 scope 中 `{vid,pid}` 匹配的设备，`device.get/open`、采集和视频控制等操作对 scope 外目标设备返回 `1105 DeviceNotInAuthScope`。
- `device_scope` 仅限制业务操作的目标设备；不会排除已连接成者设备参与 API Key 的自动正式化判定。
- 其他业务方法默认都要求当前连接已有合法会话

常见失败码：

- `1100`：需要认证
- `1101`：API Key 非法
- `1102`：API Key 已过期
- `1103`：`session_token` 非法或已过期
- `1107`：当前会话不具备目标 capability
- `1108`：离线授权码非法
- `1109`：在线授权服务不可用
- `1110`：配额已耗尽
- `1111`：离线授权码与当前机器不匹配

## 与 Video WS 的关系

- `device.close`、`video.start`、`video.stop`、`video.set_format` 仍然走 command WS
- video WS 只负责视频帧输出和流相关事件
- video WS 使用 `session_token + stream_id` 建连

示例：

```text
ws://127.0.0.1:17091?session_token=ss-v1-xxxx&stream_id=stream-001
```

启用 TLS 时，video channel 的等价地址为：

```text
wss://127.0.0.1:18091?session_token=ss-v1-xxxx&stream_id=stream-001
```

## 时序示例

```mermaid
sequenceDiagram
    participant Client
    participant CommandWS as 指令 WebSocket
    participant App as 应用层
    participant Auth as Auth Provider

    Client->>CommandWS: Connect ws://127.0.0.1:17090
    CommandWS-->>Client: WebSocket accepted
    Client->>CommandWS: auth.create_session(api_key)
    CommandWS->>App: route request
    App->>Auth: 校验 api key 并签发 session
    Auth-->>App: session_token + auth_context
    App-->>Client: auth.create_session response
    Client->>CommandWS: auth.get_context
    App-->>Client: auth context response
    Client->>CommandWS: capture.take
    App->>Auth: 必要时先消费 quota
    App-->>Client: business response
```

## 在线 AI：图像增强与 OCR（结果版本 1.0）

Open SDK 在线 AI 使用当前连接已经验证的 `online_api_key`，不使用成者云用户 Bearer。
服务端按 App 已启用能力与 Key AI scope 的交集鉴权，并使用开放平台账号积分。
本地 OCR 的等级、语言和导出协议保持不变；SDK Local 的旧 V1 增强与额度确认也保持不变。

### 能力分类

- 对外文档列出五项在线图像增强能力：`doc_crop_enhance`、`remove_handwriting`、`doc_repair`、
  `document_denoise`（文档去污）、`exam_enhance`（试卷增强）。
  继续通过 `image.enhance` 和 capture 的增强 pipeline 调用。
- 在线通用识别：`text_extract`、`handwriting_recognition`、`picture_translation`、
  `formula_recognition`、`question_recognition`；文档分析 `document_parse` 继续由在线 OCR 命令支持。
- 证件与票据十项：`id_card_recognition`、
  `social_security_card_recognition`、`hk_macau_travel_permit_recognition`、
  `degree_certificate_recognition`、`vehicle_license_recognition`、`driver_license_recognition`、
  `medical_report_recognition`、`pharmaceutical_inspection_report_recognition`、
  `overseas_receipt_recognition`、`vat_invoice_recognition`。其中医疗报告使用全文与文字块，
  其余返回结构化字段；不把文字块当作服务端已解析的字段。
- 证件照生成及尚未开放的客户端能力不属于本次 SDK 白名单。图片翻译属于 OCR，并可返回翻译图。

`image.enhance_capabilities` 合并本地能力与在线能力；在线 `available` 以当前 Key 的云端目录为准，
不能仅因存在 API Key 就声称已开通。原别名 `document_rectify_enhance`、`remove_background_texture`
分别规范化为 `doc_crop_enhance`、`doc_repair`。

### 在线 OCR 命令

| 方法 | 参数 | 结果 |
| --- | --- | --- |
| `ocr.online_capabilities` | 无 | `capabilities[]`、`result_schema_versions[]`；只返回 SDK 支持且云端授权的 OCR |
| `ocr.online_recognize` | 单图 `input_upload_id` 或 `input_path`，`capability`（默认 `text_extract`），`options` 对象，可选 `client_request_id` | `accepted`、`task_id`、`task` |
| `ocr.online_get` | `task_id` | `task_id`、`task` |
| `ocr.online_cancel` | `task_id` | `cancelled`、`cancellation_scope: "local"`、`warning`、`task` |

`task` 包含 `task_id/client_request_id/capability/status/phase/progress/cloud_status/cloud_request_id`、
`result_schema_version/result`、`point_cost/point_status`、`output_path/assets`、`message/error/cancel_requested`。
SDK `status` 为 `queued/running/completed/failed/cancelled`；`cloud_status` 保留云端状态。
`result` 是版本 1.0 的标准业务 payload，不是供应商原始 JSON。

即使云端同步完成，`online_recognize` 也返回同一种任务结构。
`SUCCESS + RESERVED` 表示业务结果成功而积分结算尚在处理中，不应重提任务。
任务查询、取消及本地制品下载受创建连接约束；连接关闭、销毁授权或换 Key 会撤销该连接的在线任务/制品索引。

### 幂等、计费和取消

- SDK 请求云端前先检查结果版本 1.0 与有效能力。没有新版 Open AI Provider 或服务契约时不回退 V1。
- 显式 `client_request_id` 用于同一业务提交的重试，参数及输入不变才能重放；省略时 SDK 生成唯一 ID。
  图像 pipeline 每个父任务仅生成一次随机 namespace，各步骤和页面派生稳定子 ID，不依赖重启后会复用的本地序号。
- Open AI 自行预扣、确认或释放积分；Open 图像、capture、OCR 不再额外调用旧 `sdk/auth/consume`。
- 当前 Open AI 没有远端取消接口。`online_cancel` 停止本地等待、传输和结果发布，
  **不能保证云端任务取消，也不承诺退款**；已提交的任务仍可能完成并消费积分。
- “已取消”快照不等于实际网络/写盘已经退出；`storage.cleanup_temp` 在实际任务尚活跃时返回 `StorageBusy`。
- 返回 Web 的资产 URL 只指向本地授权下载；云对象 ID 不通过 JavaScript Number 往返。

Demo 的「云端能力」栏目按在线通用识别、证件与票据、图像处理展示单图、单能力调用，
无需手工配置图像增强工作流。原有 OCR 页的本地/在线切换仅决定文字提取走
`ocr.extract_text` 还是 `ocr.online_recognize`。
默认仍为本地，不自动上传、不自动降级；`ocr.recognize/get/cancel` 的本地导出流程不受影响。
