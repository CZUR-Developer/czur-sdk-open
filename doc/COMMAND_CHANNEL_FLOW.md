# CZUR Open SDK Command Channel

[中文版本](./COMMAND_CHANNEL_FLOW_ZH.md)

## Overview

This document describes the public command WebSocket flow that is currently implemented in `sdk_open`.

Core rules:

- the command WebSocket is established first
- WebSocket handshake itself stays anonymous
- the long-lived API key is sent through `auth.create_session`
- the server binds the returned `session_token` to the current command connection
- later business requests do not resend auth fields
- offline API keys can be locally unlocked through `auth.activate_offline`
- `capture.take`, `image.process`, `image.process_page`, `image.apply_color_mode`, and `file.convert` are quota-controlled methods

Default endpoint:

- `ws://127.0.0.1:17090`
  - retained plaintext command channel
- `wss://127.0.0.1:18090`
  - TLS command channel available when `SDK_TLS_ENABLED=1`

## Connection Model

The client first opens the command lane:

```text
ws://127.0.0.1:17090
```

With TLS enabled, clients can instead connect to:

```text
wss://127.0.0.1:18090
```

After the socket is ready:

- `system.*` methods can be called directly
- `auth.create_session` validates the API key and issues a connection-bound `session_token`
- `auth.get_context` returns the current `auth_context`
- `auth.activate_offline` upgrades one offline API key from limited mode to unlocked mode on the local machine
- `auth.refresh_session` rotates the session token
- business methods reuse the bound session implicitly

## Request Shape

Unified request format:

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

Notes:

- `request_id` is the only public request identifier
- `method` is the command method
- `params` carries method parameters
- `client` carries optional source and tracing metadata
- requests do not carry `auth.session_key` or `auth.session_token`

## Response Shape

Unified response format:

```json
{
  "request_id": "req-001",
  "code": 0,
  "message": "ok",
  "data": {},
  "ts": 1710000000
}
```

### Unique device SN in `device.open`

After a successful open, response `data` includes the optional string `device_sn` only when
a device command returns a valid unique SN. This is neither the UVC enumeration/connection
serial nor `device_id`; neither those identifiers nor cached values are used as a fallback.
If reading is unsupported, fails, or returns invalid data, `device_sn` is omitted (not an empty
string or `null`), without changing the original open result. `device.list` and `device.get`
do not return this field. Clients must allow it to be absent.

Partial `data` example with an illustrative SN; all other response fields remain unchanged:

```json
{
  "device_id": "04fc:6333:01.00.00:b1d6",
  "opened": true,
  "device_sn": "AM3300123456789A"
}
```

### `device.switchTrueColorMode`

`features.true_color_mode` in `device.list`, `device.get`, and `device.open` reports whether the model supports true-color switching, not whether true color is currently enabled. The value comes from `TrueColorMode` in the current model configuration; a missing or `false` entry returns `false`. Existing `features.image_transfer_protocol` behavior is unchanged. The SDK does not add the client's firmware-version probing.

| Parameter | Type | Notes |
| --- | --- | --- |
| `device_id` | string | Required, non-empty device ID. |
| `enabled` | boolean | Required. `true` selects photo mode (true color on); `false` selects document mode (true color off). A missing or incorrectly typed value returns `1002 InvalidParams`; it does not default to off. |

- Requires a valid bound session, matching capability, and device auth scope. Does not consume capture or image-processing quota.
- Call `device.open` first. Switching is allowed during preview and does not actively stop or restart the video stream. An active still capture returns `1201 DeviceBusy`.
- Success returns `data.device_id`, `data.enabled`, and `data.applied=true`. `enabled` echoes the successfully submitted target; `applied` means the underlying command succeeded, not that the hardware state was read back.
- Applies immediately only. The SDK does not persist the choice, restore it when reopening the device, or change the model capability flag. This method is separate from image post-processing through `color_mode` / `image.apply_color_mode`.

| Error | Meaning |
| --- | --- |
| `1002 InvalidParams` | A required parameter is missing, empty, or incorrectly typed. |
| `1105 DeviceNotInAuthScope` | Device is outside the current session's auth scope. |
| `1200 DeviceNotFound` | Device does not exist. |
| `1201 DeviceBusy` | A still capture is in progress. |
| `1203 DeviceNotOpen` | Device is not open. |
| `1204 DeviceModelUnsupported` | Model configuration does not declare true-color switching support. |
| `1901 ProviderNotReady` | Provider or private entry point is not ready. |
| `1902 ProviderCallFailed` | The underlying true-color switch command failed. |

Request example (authenticate and open a supported device first; the device ID is illustrative):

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

Successful response example:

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

## Event Shape

Server-pushed events stay separate from request/response traffic:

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

## Auth Flow

### 1. Open the command WebSocket

The socket is opened without embedding the API key in the handshake URL.

### 2. Create a bound session from the API key

```json
{
  "request_id": "req-auth-001",
  "method": "auth.create_session",
  "params": {
    "token": "sk-sq-v1-xxxx"
  }
}
```

Successful response example:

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

### 3. Read the current auth context

```json
{
  "request_id": "req-auth-ctx-001",
  "method": "auth.get_context",
  "params": {}
}
```

### 4. Unlock an offline API key on the local machine

Only offline API keys use this step. The client obtains a machine-specific auth code through the private licensing workflow and then calls:

```json
{
  "request_id": "req-auth-offline-001",
  "method": "auth.activate_offline",
  "params": {
    "auth_code": "CZUR-xxxx"
  }
}
```

On success:

- `auth_context.entitlement_state` changes from `offline_trial` or `offline_limited` to `offline_unlocked`
- a fresh `session_token` is returned immediately
- local quota enforcement for `capture.take`, image-processing methods, and `file.convert` stops

### 5. Call business methods

Business requests do not resend the session:

```json
{
  "request_id": "req-capture-001",
  "method": "capture.take",
  "params": {
    "device_id": "device-001"
  }
}
```

The runtime validates:

- connection-bound session existence
- capability membership
- device scope when applicable
- quota consumption for `capture.take`, image-processing methods, and `file.convert`

Paper processing extension parameters are passed through `params.profile.capture` in capture methods and through top-level `params.single_page` / `params.curved_book` in `image.process` or `image.process_page`. Single-page mode supports:

- `single_page.crop_border.enabled/width/height`: crop-border switch and margins. `width/height` are clamped to `-100..100`.
- `single_page.id_card_round_corner`: ID card rounded-corner padding.
- `single_page.auto_rotate`: automatic page rotation.
- `single_page.smart_black_edge_optimize`: smart black-edge optimization, enabled by default.
- `single_page.multi_target_paging`: multi-target auto paging; may produce multiple page assets.
- `single_page.realtime_detect_rects`: capture/video-flow only. Whether the video stream returns realtime detection boxes. When disabled, the backend does not run per-frame detection.

Curved-book mode supports:

- `curved_book.remove_finger.enabled`: remove-finger switch.
- `curved_book.remove_finger.finger_type`: `with_sleeve` or `without_sleeve`.
- `curved_book.smart_paging`: split into left/right pages; disabled means output one flattened image.
- `curved_book.crop_border.enabled/width/height`: crop-border switch and margins.
- `curved_book.auto_complete`: automatic page completion.
- `curved_book.auto_deskew`: corrects text-line skew on each page after flattening and splitting. Defaults to `true` and applies when `smart_paging` is enabled.

Standalone `image.process` curved-book processing uses edge-based flattening only. Laser-line flattening is only available in the capture flow for supported devices, because it requires device laser calibration data and the laser image captured together with the original image.

`video.set_profile` can update `single_page.realtime_detect_rects` and `single_page.multi_target_paging` at runtime without reopening the video stream.

`image.process` is kept as a compatibility method that runs paper processing, color mode, and format conversion in one call. New integrations should prefer the split methods:

- `image.process_page`: runs only page/paper processing and keeps the source image format.
- `image.apply_color_mode`: runs only color mode processing and keeps the source image format.
- `file.convert`: performs file conversion for image inputs, including JPG/PNG/TIFF image format conversion and image-to-PDF/OFD/TIFF document generation.

Compatibility `image.process` example:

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

Split page-processing example:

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

Split color-mode example:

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

Image and document conversion belongs to `file.convert`. The flat legacy shape is still supported:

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

The recommended structured shape accepts one or more uploaded images, or one uploaded PDF/OFD/TIFF document:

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

Supported targets are `jpg`, `jpeg`, `png`, `tiff`, `pdf`, and `ofd`. JPG/PNG targets are per-page/per-image outputs. PDF/OFD/TIFF targets can be either one multi-page file or one file per page/image. `export_type: "single-page"` writes outputs to `target.dir` and returns `output_paths`.

`system.info` reports the service platform in `software.platform` (`harmony`, `windows`, `macos`, or `linux`). For Harmony services, the file conversion Demo leaves the output path and directory empty by default so SDK writes into its application sandbox task asset directory. Desktop services retain their existing defaults. Platform selection uses the service response, independently of the browser OS. Explicit paths are still honored and must be writable by the service process.

`file.convert` treats every source as an ordered page set. Image inputs contribute one page per image. PDF/OFD/TIFF inputs can be split or converted by page with `source.pages`, using a 1-based expression such as `"all"` or `"1,3-5"`.

| Source | Target | `export_type` | Behavior |
| --- | --- | --- | --- |
| one or more images | `pdf` / `ofd` / `tiff` | `multi-page` | merge images into one multi-page file |
| one or more images | `jpg` / `png` / `tiff` / `pdf` / `ofd` | `single-page` | write one output file per image |
| PDF/OFD/TIFF document | `jpg` / `png` / `tiff` | `single-page` | render each selected page to one image/TIFF file |
| PDF/OFD/TIFF document | `pdf` / `ofd` / `tiff` | `single-page` | write one single-page document per selected page |
| PDF/OFD/TIFF document | `pdf` / `ofd` / `tiff` | `multi-page` | merge selected pages into one output document |

JPG and PNG targets only support `export_type: "single-page"`. PDF/OFD/TIFF document sources currently accept one input document per request. Cross-format document conversion is page-visual conversion; it does not preserve text or vector semantics.

`file.convert.options.quality` keeps the existing public integer parameter; no new external compression parameter is required. It controls output image/JPEG quality for conversion outputs, including PDF/OFD/TIFF or image targets where pages are rendered or embedded as images.

Document split example:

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

The demo site uploads local browser-selected files with `POST /api/uploads/files` on the asset service (`http://127.0.0.1:17082` by default). With TLS enabled, external HTTPS callers can use `https://127.0.0.1:18082`. The request must be multipart form-data with field `file` and `Authorization: Bearer <session_token>`. The response returns `upload_id` and an original asset. Image methods can use image upload IDs; `file.convert` can use image, PDF, OFD, or TIFF upload IDs.

For `selected_area`, pass frontend-scaled points in `params.selected_area.points` and the coordinate basis in `params.selected_area.source.width/height`. The backend scales those points to the real input image size before cropping. The response returns `output_path` for the first page and `outputs[]` for single or multi-page results.

OCR and recognition methods:

- `ocr.extract_text`: runs lightweight OCR on one image and returns text blocks with image-space rectangles. The optional `language` parameter selects the CZOCR recognition language.
- `ocr.recognize`: starts an asynchronous OCR export task. It accepts `input_upload_ids` or `input_files`, optional `output_path` or `output_dir`, `format`, `language`, and optional export parameters such as `encoding`, `paperSize`, `exportType`, `ocrPreference`, `quality`, and `exportFormat`. One language applies to every input image in the task. Supported export formats are `txt`, `pdf`, `docx`, `xlsx`, `ofd`, and `json`. `quality` remains the existing public parameter; for Linux PDF/OFD OCR export it controls image-layer export compression quality. OCR recognition still runs on the original uploaded/input images, not on compressed temporary export images, to avoid reducing recognition accuracy.
- `ocr.get`: returns the current OCR task snapshot.
- `ocr.cancel`: requests cancellation of one OCR task.
- `recognition.barcode_detect`: detects barcode/QR content from one static image. Realtime barcode recognition belongs to the capture/video flow and is not started by this method.

Both OCR methods accept one CZOCR language code in `params.language`. Omitting it is equivalent to `"auto"`. `auto` preserves the current engine default, which currently uses the Simplified Chinese (`ch`) model; it does not promise universal language detection. An explicitly empty value, a non-string value, an unknown code, or a currently disabled code returns `InvalidParams` instead of silently falling back.

Supported codes are: `auto`, `ch`, `hu`, `en`, `rs_latin`, `fr`, `id`, `de`, `oc`, `japan`, `is`, `korean`, `lt`, `chinese_cht`, `mi`, `af`, `ms`, `it`, `nl`, `es`, `no`, `bs`, `pl`, `pt`, `sk`, `cs`, `sl`, `cy`, `sq`, `da`, `sv`, `et`, `sw`, `ga`, `tl`, `hr`, `tr`, `uz`, `la`, `ru`, `be`, `uk`, `th`, `el`, `ku`, `lv`, `mt`, `ro`, `fi`, `eu`, `gl`, `lb`, `rm`, `ca`, `qu`, `te`, `rs_cyrillic`, `bg`, `mn`, `ady`, `kbd`, `av`, `inh`, `ce`, `lki`, `lez`, `kk`, `ky`, `tg`, `mk`, `tt`, `ba`, `udm`, `kv`, `bua`, `xal`, `tyv`, `sah`, `kaa`, `ar`, `hi`, `mr`, `ne`, `bh`, `mai`, `bho`, `mah`, `new`, `gom`, and `ta`.

OCR text extraction example:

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

OCR export example:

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

When `multi-page` omits `output_path`, SDK writes the result into its task asset directory and returns a downloadable URL in `data.task.assets[].download_url`, so clients can download it into a user-owned final path.

Use `exportType: "single-page"` with `output_dir` to export one file per input image. The response includes `data.output_paths`, `data.task.output_paths`, and downloadable assets.

OCR task query/cancel examples:

```json
{ "request_id": "req-ocr-get-001", "method": "ocr.get", "params": { "task_id": "ocr-1" } }
{ "request_id": "req-ocr-cancel-001", "method": "ocr.cancel", "params": { "task_id": "ocr-1" } }
```

Barcode detection example:

Omitting `formats` or passing an empty array enables QR, Data Matrix, PDF417,
Aztec, MaxiCode, Code39, Code93, Code128, Codabar, ITF, EAN8/13, UPCA/E, RSS14,
and RSS Expanded. An explicit list restricts detection, for example `["datamatrix"]`.
Existing aliases such as `data_matrix`, `qr_code`, and `code_128` remain accepted,
case-insensitively. `detect_type` remains a legacy parameter alias.
`upc_ean_extension` is an EAN/UPC modifier and cannot be read independently.

Static detection uses the shared client/SDK module at the original resolution with
bounded binarization passes. Windows/macOS use ZXing-C++ 3.1.1 and read multiple
symbols per pass. Linux keeps the existing legacy decoder, reads one symbol per
pass, tries rotation/inversion and binarization, and merges results. Linux does not
guarantee full multi-symbol coverage or 20/20 detection of difficult samples; its
Ubuntu image and compiler requirements remain unchanged.

`detected` means at least one symbol was read; `count` equals the length of `barcodes`.
Each entry retains the legacy `format` ID and `format_name`, decoded `text`, and
`points` in original-image coordinates. The modern backend returns four corners;
Linux retains native decoder points, including two-point positions for some linear
codes. Results are ordered top to bottom and left to right within a row. Identical
content at different positions remains separate. Enhanced decoding of large images
takes additional processing time. Realtime recognition uses the existing capture pipeline.

```json
{
  "request_id": "req-barcode-001",
  "method": "recognition.barcode_detect",
  "params": {
    "input_upload_id": "img-1760000000-1"
  }
}
```

### 6. Refresh or destroy the session

Supported lifecycle methods:

- `auth.refresh_session`
- `auth.destroy_session`

## Offline and Online API Keys

### Offline API key

- license mode: `offline_api_key`
- a compatible CZUR device can directly enter `offline_unlocked` without a Host code; otherwise the default state is `offline_trial` when `host_auth_mode=activation_required`, and legacy keys without Host activation use `offline_limited`
- local machine code is exposed in `auth_context.machine_code`
- `commercial_authorized` is preserved in `auth_context`, but does not block offline host activation
- `capture.take`, image-processing methods, and `file.convert` are locally quota-limited before either CZUR-device automatic formalization or Host activation
- `auth.activate_offline` upgrades the current key to `offline_unlocked` after a valid Host auth code; it remains available to persist Host activation after automatic formalization

### Online API key

- license mode: `online_api_key`
- validation is performed through the configured HTTP auth service
- `commercialAuthorized=false` or a missing field becomes `online_trial` when no compatible CZUR device is connected; successful commercial authorization becomes `online_validated`
- ordinary CZUR-owned devices may locally formalize VIP/SVIP; CZUR devices configured with `SpecialAuthorization=true` may also formalize SVIP+. Automatic formalization does not fabricate `commercial_authorized`
- quota checks for `capture.take`, image-processing methods, and `file.convert` are delegated to the same remote auth service
- the current build supports `http://...` online auth endpoints directly

## Access Rules

- `system.*` is anonymous
- `auth.create_session` is anonymous
- `auth.get_context`, `auth.refresh_session`, `auth.activate_offline`, and `auth.destroy_session` require a valid bound session

## Device Scope Rules

- An empty `device_scope` does not restrict business devices.
- A non-empty `device_scope` is a `{vid,pid}` allowlist: `device.list` hides other devices, and `device.get/open`, capture, and video-control operations return `1105 DeviceNotInAuthScope` for an out-of-scope target.
- The scope constrains the business-operation target only; it does not exclude a connected CZUR device from API Key automatic-formalization detection.
- all other business methods require a valid bound session by default

Common auth failures:

- `1100`: auth required
- `1101`: API key invalid
- `1102`: API key expired
- `1103`: session token invalid or expired
- `1107`: capability not allowed
- `1108`: offline auth code invalid
- `1109`: online auth service unavailable
- `1110`: usage limit exceeded
- `1111`: offline binding mismatch

## Relation to Video WS

- `device.close`, `video.start`, `video.stop`, and `video.set_format` stay on the command lane
- the video lane is reserved for stream output and stream-related events
- video WebSocket still uses `session_token + stream_id`

Example:

```text
ws://127.0.0.1:17091?session_token=ss-v1-xxxx&stream_id=stream-001
```

With TLS enabled, the equivalent video endpoint is:

```text
wss://127.0.0.1:18091?session_token=ss-v1-xxxx&stream_id=stream-001
```

## Sequence Example

```mermaid
sequenceDiagram
    participant Client
    participant CommandWS as Command WebSocket
    participant App as Application Layer
    participant Auth as Auth Provider

    Client->>CommandWS: Connect ws://127.0.0.1:17090
    CommandWS-->>Client: WebSocket accepted
    Client->>CommandWS: auth.create_session(api_key)
    CommandWS->>App: route request
    App->>Auth: validate api key and issue session
    Auth-->>App: session_token + auth_context
    App-->>Client: auth.create_session response
    Client->>CommandWS: auth.get_context
    App-->>Client: auth context response
    Client->>CommandWS: capture.take
    App->>Auth: consume quota if needed
    App-->>Client: business response
```
