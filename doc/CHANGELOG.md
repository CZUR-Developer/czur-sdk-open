# Changelog

[中文版本](./CHANGELOG_ZH.md)

All notable changes to the CZUR Open SDK are documented in this file.

## [0.1.5] - 2026-12-18

### Added

- Added Windows MSIX package support for the SDK Open service runtime, including architecture-specific packaging, installation and uninstallation wrappers, and signing integration.

### Fixed

- Fixed a Windows hard-grab preview issue where the recognition rectangle for a single page could be lost. Hard-grab preview rectangles are now preserved.

## [0.1.4] - 2026-12-08

### Added

- Added the `features.true_color_mode` capability field to device descriptors.
- Added `device.switchTrueColorMode` to enable or disable true-color mode.
- Added true-color controls to the Web Demo.
- Expanded online capabilities to include text extraction, handwriting, question and formula recognition, image translation, ID and receipt recognition, and image processing. Added the `ocr.online_*` commands.
- Added a dedicated Cloud Capabilities section to the Web Demo with 23 capabilities across three tabs. Text extraction supports switching between local and online modes and previews recognition regions.
- Added automatic text-line deskew for curved books. When smart paging is enabled, each page is deskewed after flattening and splitting by default. Set `curved_book.auto_deskew` to `false` to disable deskew.

### Changed

- Moved the four existing online image enhancement operations to the shared cloud module. They now use Open Platform AI points.

## [0.1.3] - 2026-11-26

### Added

- Added `region` metadata to API Key generation and parsing, preserving the value through the auth context, session lifecycle, Demo site, and Admin site's recent auth events. Legacy API Keys without a declared region are reported as `default`.

### Fixed

- Fixed OCR runtime compatibility issues on Linux ARM builds.
- Fixed other known issues to improve SDK Open runtime stability and package usability.

## [0.1.2] - 2026-11-06
### Fixed

- Fixed macOS installation and upgrade failures caused by partially migrated TLS certificate/key pairs or unreadable installer-managed private keys. Managed credentials are now synchronized and recovered as one validated set, while valid customer-provided credentials remain unchanged.
- Fixed SDK Open LaunchAgent startup after a fresh installation, upgrade, certificate rotation, or login on both Apple Silicon and Intel Macs. The 397-day leaf-certificate lifetime and 90-day renewal window remain unchanged.
  
## [0.1.1] - 2026-11-05

### Changed

- Improved static barcode and QR code recognition on Windows and macOS, including Data Matrix and recognition of rotated, inverted, low-contrast, and colored-label images.
- Improved detection of multiple barcodes in a single image, preserving identical content at different positions while removing duplicate detections of the same barcode.
- Optimized static recognition efficiency by avoiding repeated decoding of identical image inputs and processing independent scan passes in parallel on Windows and macOS.


## [0.1.0] - 2026-10-23

### Fixed

- Fixed an issue where frames could be dropped during photo capture in specific scenarios.

## [0.0.9] - 2026-10-22

### Added

- `device.open` now returns the device serial number (SN) after successfully opening the device.
- Added a rotation mechanism for the local TLS CA certificate.

### Changed

- Upgraded the CZOCR recognition model to support 89 languages.

### Fixed

- Fixed an issue where Safari on macOS rejected the CA certificate because its validity period was too long.

## [0.0.8] - 2026-09-28

### Changed

- Optimized the capture pipeline to support asynchronous processing of capture streams.

## [0.0.7] - 2026-09-16

### Added

- Added support for macOS 11 and later.

### Changed

- Reduced the package size.

### Fixed

- Fixed an issue with Chinese installation paths in the Windows version.
- Fixed known issues to improve runtime stability.

## [0.0.6] - 2026-08-28

### Added

- Bundled the Microsoft Visual C++ Runtime with the Windows package to simplify deployment on target systems.
- Added `capture.session.get` and `capture.session.updated` to read and push capture statistics for the current Command WS connection.
- Added `capture_source`, `acquisition_status`, and `processing_status` to `capture.get` to distinguish capture origin, original-image acquisition state, and processing state.

### Changed

- Later image processing on a device no longer blocks manual capture or hard-grab. The per-device capture interval is 1500 ms; rate-limited requests return `RateLimited (1004)` and `retry_after_ms`.
- The external SDK enables TLS by default. Asset, Command, and Video use the HTTPS/WSS endpoints on `sdk-runtime.localhost` by default.
- Trial quota for restricted capabilities before commercial authorization is now limited to 200 calls.

### Fixed

- Fixed an intermittent capture-time issue that could occur during the capture workflow.
- Addressed Windows TWAIN driver runtime issues to improve driver startup and operation stability.

## [0.0.5] - 2026-08-11

### Added

- Added TLS support for HTTP and WebSocket connections.

### Fixed

- Fixed CZUR device entitlement checks to enforce the authorized device scope.

## [0.0.4] - 2026-07-24

### Added

- Added Windows runtime and package support for 32-bit builds.
- Added `storage.cleanup_temp` to clean completed SDK-managed temporary tasks and cache files; cleanup is rejected while tasks are active.
- Added `profile.output.quality` and `profile.output.target_size` for capture profiles, allowing callers to request JPG output quality and target capture output size buckets.
- `device.open` responses now include `capture_output.target_sizes`, listing target output resolution options supported by the opened device.
- Updated the demo with capture output controls and a temporary-storage cleanup verification page.

### Fixed

- Fixed the OCR demo default output path, Linux cleanup-directory compatibility, and package validation issues.

### Compatibility Notes

- New command method: `storage.cleanup_temp`.
- New optional capture profile fields: `output.quality` and `output.target_size`.
- New optional `device.open` response field: `capture_output`.

## [0.0.3] - 2026-07-10

### Added

- Added the `device.added` device-attach event so the demo can refresh the authorized device list after hot-plug changes.
- Hard-grab events can now create asynchronous capture tasks and reuse the current preview/capture profile plus image-enhancement workflow.
- Auth context responses now include more state information for client-side entitlement, licensed tier, and trial-state display.

### Changed

- Improved device removal events: opened or previewing devices report the exact `device_id`, while unopened devices only report an inventory change to avoid exposing unauthorized device details.
- `ocr.recognize` now uses an isolated temporary directory for Linux PDF/OFD quality handling, while OCR still runs on the original input images to avoid recognition loss.
- Clarified that `file.convert.options.quality` remains the public quality parameter for image-layer and rendered-page outputs.
- Improved API Key validated/trial state handling and local activation recovery so capability checks are more stable across authorization modes.

### Fixed

- Fixed authorization state being overwritten by defaults, preventing mismatches between displayed state and capability checks.
- Fixed local offline activation restore behavior, improving authorization-state stability after runtime restart.
- Fixed Windows runtime loading for the private auth DLL and private Provider dependency copying.
- Fixed cleanup and error semantics when device close, video stop, and device removal happen together, reducing stale preview state, pending captures, and duplicate events.

### Compatibility Notes

- New command event: `device.added`.
- Auth context responses include additional state fields; legacy offline keys and existing local quota behavior remain compatible.

## [0.0.2] - 2026-06-26

### Added

- Added Windows Service mode for `sdk_open_app.exe` while keeping console startup for debugging.
- Added device action and removal support for capture workflows, including `capture.set_turn_detect`, `capture.turn_detected`, `capture.hardgrab_detected`, and `device.removed`.
- Added OCR downloadable task assets and runtime version metadata.

### Changed

- `ocr.recognize` can now use SDK-managed output paths when `output_path` / `output_dir` is omitted, supports `output_format` as a `format` alias, and returns downloadable `task.assets`.
- `video.set_profile` now accepts both nested and inline profile payloads; `capture.get` now returns a normalized task payload.
- Improved auth context responses and configurable demo command/video WebSocket endpoints.

### Fixed

- Fixed local authorization, offline activation, auth context serialization, and session storage stability.
- Fixed device video start/stop, video format setting, device close cleanup, and capture task exception handling.
- Fixed OCR export/download responses, demo routing and runtime event display, SANE unavailable responses, and Windows build/private Provider compatibility.

### Compatibility Notes

- New command method: `capture.set_turn_detect`.
- New command events: `capture.turn_detected`, `capture.hardgrab_detected`, and `device.removed`.
- New device action/event Provider APIs are optional; default implementations preserve compatibility for existing Providers.

## [0.0.1] - 2026-06-17

### Added

- Introduced the standalone `sdk_open_app` runtime for CZUR Open SDK.
- Added the four-layer runtime structure covering transport, application, facade, and provider interface boundaries.
- Added local HTTP services for admin, demo, and asset access.
- Added command WebSocket support for system, auth, device, video, capture, image, and file conversion commands.
- Added video WebSocket support for preview frame streaming and related video events.
- Added API Key based session creation, session refresh, session destruction, auth context lookup, and offline API Key activation flow.
- Added quota-controlled business methods for capture, image processing, page processing, color mode application, and file conversion.
- Added public provider interfaces and DTOs for device, graphic, image enhancement, OCR, OFD, recognition, SANE, and authorization capabilities.
- Added a mock provider bundle so the runtime can be built and exercised without exposing private capability-library types.
- Added bundled admin and demo web sites for local runtime management and SDK workflow verification.
- Added public documentation for runtime architecture, command channel flow, and SDK error codes.

### Platform

- Linux is the first implemented platform.
- Windows and macOS support are planned for later versions.
