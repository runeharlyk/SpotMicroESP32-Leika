# API

The firmware serves the web app, one camera stream and one WebSocket, all on port 80.
It has no TLS, so the schemes are `http://` and `ws://`.
There is no authentication; reach the robot only from a network you trust.

Everything except the camera stream travels over the WebSocket at `/api/ws` as binary Protocol Buffers.
The former per-feature REST endpoints (`/api/system/*`, `/api/wifi/*`, `/api/servo/*`, `/api/files`, and so on) no longer exist.
See [websocket.md](websocket.md) for the framing, subscriptions, reply codes and telemetry.
Over a USB cable, the same requests travel over the serial link, and on the board's native USB port the streams and controls too, see [serial.md](serial.md); over Bluetooth LE on boards with PSRAM, see [bluetooth.md](bluetooth.md).

## HTTP

| Method | Path               | Description                                                                |
| ------ | ------------------ | -------------------------------------------------------------------------- |
| GET    | /api/ws            | WebSocket upgrade                                                          |
| GET    | /api/camera/stream | JPEG frames as `multipart/x-mixed-replace`; only when the build has a camera and it started; up to three viewers, sent from one task off the server's, 503 for a fourth |
| GET    | /\*                | The embedded web app; a path outside `/api/` falls back to `index.html` |

An unknown path under `/api/` answers 404.
The firmware sets no CORS headers.
Only the WebSocket upgrade has its `Origin` checked; see [websocket.md](websocket.md#connection).

## Requests over the WebSocket

Each row is a `CorrelationRequest` field in `platform_shared/message.proto` and the `CorrelationResponse` field that answers it.
The reply carries the request's `correlation_id`, a `status_code` and, on refusal, an `error_message`.
Field names below are the proto names; the TypeScript client uses camelCase.

### System

| Request                      | Response                      | Description                                                              |
| ---------------------------- | ----------------------------- | ------------------------------------------------------------------------ |
| `features_data_request`      | `features_data_response`      | Variant, firmware version, device id, robot name, hostname, and per sensor whether it was detected and whether it is active |
| `robot_name_update`          | `features_data_response`      | Rename the robot; 400 when the name is refused                           |
| `robot_variant_update`       | `features_data_response`      | Store and switch to the variant; 400 for none or an unknown one, 409 unless the robot is deactivated. The reply leaves once the control task has switched, and reports the new variant |
| `system_information_request` | `system_information_response` | Heap, CPU, flash and filesystem figures plus static chip information     |
| `system_restart`             | none (empty 200)              | Restart; the reply leaves first, as the restart is deferred by 250 ms    |
| `system_reset`               | none (empty 200)              | Delete the stored settings, then restart                                 |

### Firmware update

Over the WebSocket only; see [websocket.md](websocket.md#firmware-update) for the sequence.

| Request      | Response         | Description                                                                                         |
| ------------ | ---------------- | --------------------------------------------------------------------------------------------------- |
| `ota_start`  | none (empty 200) | Open the free app slot for an image of `size` bytes; 409 unless deactivated or while an update runs, 413 when it does not fit, 415 when too small to be an app image, 507 without a second slot |
| `ota_chunk`  | none (empty 200) | Write chunk `index` (at most 16 KiB) in order; 400 on a gap or excess data, 415 once the head shows a non-app (e.g. factory) image; each ends the update |
| `ota_finish` | none (empty 200) | Validate the image and boot it next; 400 when incomplete, 422 when the robot rejects it              |
| `ota_download` | `ota_status` | The robot downloads the image at an `https://` URL itself; 202, 409 unless deactivated or while an update runs, 422 for another URL, 400 on `esp32-camera` and `esp32dev`, which have no room for it; progress as `ota_status` ([the robot's own download](websocket.md#the-robots-own-download)) |

### Crash dump

The stored core dump; see [websocket.md](websocket.md#crash-dump) for the download and for decoding it.

| Request              | Response                    | Description                                                                                       |
| -------------------- | --------------------------- | ------------------------------------------------------------------------------------------------- |
| `core_dump_request`  | `core_dump_report`          | Whether a dump is stored, its size and, when its checksum holds, the summary of the crash         |
| `core_dump_download` | 202, then streamed messages | Download the dump in chunks of up to 16 KiB, as `fs_download_request` does a file; WebSocket only |
| `core_dump_erase`    | `core_dump_report`          | Erase the dump; 409 unless deactivated, 500 when the erase fails                                  |

### WiFi and access point

The settings groups are read from their [state topics](websocket.md#subscriptions); the get requests (140, 150, 180, 190) are retired, and firmware from before the topics answers them.

| Request                               | Response            | Description                                                           |
| ------------------------------------- | ------------------- | --------------------------------------------------------------------- |
| `wifi_settings`                       | `wifi_settings`     | Write the station settings; the reply holds the settings now in force, which the `stored_wifi_settings` topic carries |
| `wifi_status_request`                 | `wifi_status`       | Connection status                                                     |
| `wifi_scan_start`                     | none (empty 200)    | Start an asynchronous scan                                            |
| `wifi_networks_request`               | `wifi_network_list` | The scan result, or an empty 202 while the scan is running            |
| `ap_settings`                         | `ap_settings`       | Write the access point settings, which the `stored_ap_settings` topic carries |
| `ap_status_request`                   | `ap_status`         | Access point status                                                   |

### Servo, peripherals and sensors

| Request                                                | Response              | Description                                                                                                      |
| ------------------------------------------------------ | --------------------- | ---------------------------------------------------------------------------------------------------------------- |
| `servo_settings`                                       | `servo_settings`      | Write servo centres, names and PCA9685 channels; the reply, as the `stored_servo_settings` topic, also carries the `JointModel`, which a write ignores |
| `peripheral_settings`                                  | `peripheral_settings` | Write the I2C pins and frequency, the pin map, the `ImuSettings`, which sensors are disabled, the WS2812 strip, the HC-SR04 sonars and the INA219 power sensor; a strip or a sonar on a pin it cannot use is refused with 400 |
| `i2c_scan_data_request`                                | `i2c_scan_data`       | Scan the I2C bus; answered from the sensor task                                                                  |
| `imu_calibrate_execute`                                | `imu_calibrate_data`  | Take the gyro bias and, below 15 degrees of tilt, level the IMU; answered from the sensor task                   |
| `odometry_request`                                     | `odometry`            | Read the dead reckoning; with `reset`, the estimate reached before it starts afresh ([odometry](motion_system.md#odometry)) |
| `goal_move`                                            | `goal_status`         | Walk a distance or turn an angle on the odometry; 202 with the goal's number, 409 unless in STAND or WALK or during an update, 400 for a malformed goal ([goal moves](motion_system.md#goal-moves)) |
| `goal_cancel`, `goal_status_request`                   | `goal_status`         | Cancel the goal, or read the latest goal's state and progress                                                     |
| `gait_settings`                                        | `gait_settings`       | Write each gait's stride, stand ratio and cadence, a field of 0 the variant's default and a gait left out kept; 400 with the reason for a value out of its gait's range; the reply, as the `stored_gait_settings` topic, holds every field as the gait walks it ([gait settings](motion_system.md#gait-settings)) |
| `animation_pose`                                       | none (empty 200)      | Hold a pose, as the editor's Show on robot sends it; 409 unless in STAND or holding one, or while a clip plays, 422 for a malformed pose ([show on robot](animation.md#show-on-robot)) |

### Optional services

| Request                                       | Response              | Built when                         |
| --------------------------------------------- | --------------------- | ---------------------------------- |
| `mdns_status_request`                         | `mdns_status`         | Always                             |
| `mdns_query_request`                          | `mdns_query_response` | Always; answered from its own task |
| `camera_settings_request`, `camera_settings`  | `camera_settings`     | `USE_CAMERA` and `USE_DVP_CAMERA`  |

A request that the build does not handle is answered with 501 "Unknown request", a status given to nothing else, so a client tells a build that does not handle its request, an older one or one built without the feature, from a refusal.
Firmware from before answered it with 400 and the same reason, which the app reads the same way.

### Filesystem

| Request               | Response                      | Description                                        |
| --------------------- | ----------------------------- | -------------------------------------------------- |
| `fs_list_request`     | `fs_list_response`            | List files and directories (at most 20 of each)    |
| `fs_mkdir_request`    | `fs_mkdir_response`           | Create a directory                                 |
| `fs_delete_request`   | `fs_delete_response`          | Delete a file or directory                         |
| `fs_download_request` | 202, then streamed messages   | Download a file in chunks of up to 16 KiB          |
| `fs_upload_start`     | `fs_upload_start_response`    | Begin an upload and receive its `transfer_id`      |
| `fs_cancel_transfer`  | `fs_cancel_transfer_response` | Abandon a download or an upload                    |

The filesystem responses report a refusal in their own `success` and `error` fields, with `status_code` 200.
The streamed transfer messages are described in [websocket.md](websocket.md#file-transfer).

## Reply codes

The firmware starts every reply at 200 and overrides it as follows.

| Code | Meaning                                                                                                                       |
| ---- | ----------------------------------------------------------------------------------------------------------------------------- |
| 200  | Done. `error_message` is empty.                                                                                               |
| 202  | Accepted: a download has started, or a WiFi scan result is not ready yet.                                                     |
| 400  | Refused. `error_message` is "Invalid state" for a rejected settings write, "Unknown request" for an unhandled request and "Only available over WiFi" for a filesystem or firmware update request over serial or Bluetooth; a refused rename sets no message. |
| 409  | "Deactivate first": a variant change while the robot is in a mode other than deactivated.                                     |
| 503  | "Sensor task busy": the I2C scan or the IMU calibration could not be queued.                                                  |

The settings replies (`wifi_settings`, `ap_settings`, `servo_settings`, `peripheral_settings`, `camera_settings`) always hold the settings in force, so a 400 reply shows the unchanged values.
A refused `camera_settings` write names the value and why instead of "Invalid state": one out of the range every likely sensor takes, a frame size larger than the frame buffers (SVGA), or a setting the fitted sensor does not have, such as the OV2640's sharpness and denoise.
The I2C scan, the IMU calibration and the mDNS query send their one reply later, with 200.
They send nothing if the client has disconnected in the meantime.
