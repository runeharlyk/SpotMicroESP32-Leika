# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### Added

- Adds setup over USB: the hosted app talks to the robot over the cable with the same requests as over WiFi, beside a live log console, and the web flasher hands over to it after an install
- Adds firmware updates over the air from the app, from a chosen file or from the latest release
- Adds a rollback to the previous firmware when a new one does not come up
- Adds the plain app image of every board to each release, beside its factory image
- Adds the `esp32-s3-n8r2` build for ESP32-S3 boards with 2 MB of quad PSRAM, such as the Spot Pico's, which the octal-PSRAM S3 builds left without it
- Adds a Configuration page that saves a robot's servo calibration and peripheral settings to a file and loads them back, onto the same robot or as a starting point for another
- Shows each saved robot's firmware version and build on the start page, as the robot last reported it
- Adds animations: the robot plays sit, bow and wave from the new Animations page, with a slider for each clip's parameters, and plays clips uploaded there as JSON files
- Adds an animation editor: a timeline of keyframes, body and leg poses, oscillations and sliders, previewed on the robot's 3D model as the firmware would play it, saved to the robot or downloaded as JSON
- Shows the last crash on the System Status page: the summary of the core dump the robot kept, a download of the dump to decode with esp-coredump, and an erase
- Adds a receiver for the ESP-NOW handheld controller, ported from the Hexapod: sticks, mode, gait and body height without the app, switched on in the peripheral settings
- Adds the servo supply voltage to the servo settings, entered on the servo calibration page with the speeds it allows: the servo controller's slew limit and the walk's joint speed cap follow the MG92B's rating at that voltage, live, and stay at 720 and 540 degrees per second for a robot left at 6 V
- Adds an ESP-IDF driver for two HC-SR04 sonars, set up on the Sensors page and shown on the IMU page: they ping in turn ten times a second each, timed by a GPIO interrupt, and report no echo or no sensor apart from a distance
- Adds an INA219 power sensor on the servo rail, at 0x41 by default: its voltage, current and power on the IMU page and in each telemetry network sample with the lowest voltage since the last, a low-battery cut-off that deactivates the robot after 2 s under it, and a reported stall flag, set up on the Sensors page
- Adds a Bluetooth LE link on the S3 boards with PSRAM (`esp32-wroom-camera`, `esp32-s3-n8r2`): the app drives the robot, hears its mode, gait and IMU, and changes its settings over Bluetooth, in Hexapod's framing; telemetry, files and firmware updates stay on WiFi
- Adds telemetry recording to the System Metrics page: record, stop and download a `.leika` file the simulation tools read, with its latency and IMU-noise report shown when it stops
- Drives the robot and streams its live data and telemetry over the USB cable on boards with a native USB port, in the app and in the Python client and recorder; a USB-serial chip's port still carries requests only
- Shows the robot's 3D model on the servo calibration page, posed by the PWM being set, with the Pico's knees turned through their four-bar linkage
- Adds a controller view with the robot's reported pose beside the simulation, both driven by the same sticks
- Gives the simulated servos the MG92B's torque-speed line, so they slow under load and give way past stall, with the supply voltage randomised between its 4.8 and 6.0 V ratings
- Adds terrain and payload stages to the simulation's training - a payload, bumps, slopes and stairs - advanced by how many episodes succeed
- Adds dead reckoning from the commanded feet: position, heading and distance since the last reset, in every telemetry tick, as a request that reads and resets it, and from the Python client; it counts commanded steps, so calibrate it against a tape measure
- Adds goal moves: the robot walks a distance or turns an angle itself, closed on its odometry, so a WiFi stall no longer cuts a move short; the Python client's moves and turns use them where the firmware has them
- Fuses the gyro into the odometry's heading, learning its bias while the robot stands: in the simulation a turn's heading is now within 1 % instead of 9 % short, and goal turns land on it; the feet's own heading stays in the odometry as `kinematic_yaw`
- Adds an AUTO gait, ported from the Hexapod: the crawl for a short stick and the trot for a long one, with hysteresis, changed between two steps while the robot walks on; the telemetry reports the gait walked
- Adds a climb, a toggle in the controller's Adjustments: a crawl whose feet go up, over and down, with a posture of its own, which gets the simulated Pico onto a 40 mm step the crawl stops at; not tried on a robot yet
- Adds Show on robot to the animation editor, ported from the Hexapod: the robot holds the pose being edited and follows it, from stand, until switched off, its client leaves or another mode is chosen, easing back to stance
- Adds firmware updates the robot downloads itself over its own WiFi, from an https URL checked against ESP-IDF's certificate bundle, ported from the Hexapod: the Firmware page offers to install the latest release on the robot when it has WiFi; the `esp32-camera` and `esp32dev` builds leave it out, as their app slots have no room for TLS
- Adds `servo_feasibility.py` and `servo_margin.py` to the simulation, ported from the Hexapod: the firmware's walk and animation traces against the MG92B's speed and joint travel, and how much slower servos they still follow
- Adds system identification to the simulation: `identify.py` fits the servo supply voltage, servo strength, actuator lag and IMU noise to a telemetry recording, says which of them the recording cannot pin, and re-centres the training's randomisation on the rest
- Reports the internal RAM apart from PSRAM on the System Status page: free, the largest block and the least free since boot, with the allocations refused since boot, where the heap figures count PSRAM in and so never show internal RAM running out
- Adds a sign-convention fixture, `platform_shared/sign_convention.json`, asserted by the firmware, simulation and app tests, and `docs/conventions.md`, which states the body frame, the leg numbering and the signs of the sticks, the body pose, the odometry and the goals
- Adds where each control tick's time went to the telemetry: the motion update and its state step, odometry, goal and kinematics within the compute, and within the servo write the wait for the I2C bus apart from the transfer; the recording report prints them per mode, and the System Metrics page beside the other timings
- Counts the control loop's late ticks, those still at work when the next was due, and shows them on the System Metrics page over the last two seconds and since the robot started, ported from the Hexapod
- Adds a heading hold to the controller's walk adjustments, ported from the Hexapod: a walk with its turn stick centred keeps its heading on the fused odometry instead of drifting into an arc
- Refuses an update built for another board on the robot itself, whichever way it arrives, and no longer offers one in the app; an image from before images named their board is still taken with a warning (Hexapod 87deaf5)
- A saved robot stays reachable when its `.local` name changes or does not resolve: the app keeps the name and IP it last reported, tries the other when one does not open, and leaves another robot found there alone (Hexapod f0acb01)
- The hosted app can be installed and opens without the internet after its first visit, the simulation too once it was used (Hexapod d8df7c3)

### Changed

- Answers a request the firmware does not know with 501 instead of 400, and the app says the robot's firmware does not handle it (older, or built without it), also for older firmware's 400
- Reads the flash in quad I/O on the `esp32-s3-n8r2` build, as on the Spot Pico, where it cut the control loop's compute time by a third on average and by half at the 99th percentile
- Requires one flash over the cable per robot for the first firmware that updates over the air, since it brings a new bootloader with rollback
- Moves the AI-Thinker (`esp32-camera`) to a partition table with two app slots and a 128 KB filesystem, so its flash over the cable erases its settings
- Joins the network at 20 MHz instead of 40 MHz, which kept a crowded 2.4 GHz link clear
- Sends each small socket frame as one TCP segment, and skips stream frames a client cannot take yet instead of queueing them
- Answers a subscribe to a state topic (the mode, gait, WiFi status, clip, goal and update status) with its current value and then an ack, on every link, ported from the Hexapod; a push a client could not take is sent again as the current value, and the mode and gait are no longer repeated every second
- Follows the mode, gait, WiFi status, clip status and the robot's own download in the app from their state topics with `watch()`, ported from the Hexapod: a value kept from a dropped link is marked as the last known, and firmware from before the topics is named as too old; the robot's own download no longer reads an earlier download's end as its own
- Serves the servo, peripheral, WiFi and access point settings as state topics, pushed to every client on every stored change, and reads the servo and compass settings from them in the Python client; the features say `settings_topics`
- Shows the WiFi, access point, servo, I2C and sensor settings in the app as the robot stores them, from their topics: a change saved by another client or by the robot appears at once, an edit under way is kept apart from it with a note, and firmware from before the settings topics is named as too old
- Retires the settings get requests (`wifi_settings_request`, `ap_settings_request`, `servo_settings_request`, `peripheral_settings_request`), which the settings topics replaced; the Python client still connects to firmware from before them, at the default servo supply
- Follows a goal move in the Python client by subscribing to its status again rather than asking for it, on firmware with the state topics, and `robot_animate.py` no longer ends following a clip at the idle status the subscribe is answered with
- Closes a client that stops taking frames, and finds a client that vanished without closing within seconds
- Shapes the gamepad and on-screen sticks alike: a round dead zone, and a snap to the axes so a stick pushed mostly forward walks straight instead of crabbing sideways
- Runs the I2C bus at 400 kHz, the most its IMUs, compass and gesture sensor are rated for, also on robots that stored the old 1 MHz default
- Eases the feet over half a second when stand or rest takes over, instead of snapping a foot from mid-stride: walk to stand jumped a joint up to 47 degrees in one tick
- Holds every joint inside its travel, a range per variant from the servos' travel and the robot models, before it reaches the servo board; the animation check now also warns of a clip that drives a joint past it, such as a crouch that folds a leg into the body
- Levels the standing body fully on a slope with integral action in its IMU compensation, which left half the tilt, and holds a commanded stand tilt in full instead of half of it
- Holds the stand's IMU compensation until the feet are eased in, so it no longer levels against, and integrates, the tilt the rise from rest causes by itself
- Slows the walk where a step would turn a joint faster than 540 degrees per second, instead of commanding up to 2,000 degrees per second that the servos clipped into shorter, later steps: the step keeps its shape and takes longer
- Shortens the walk's stroke, the crawl's body shift and the step height where they would put a foot out of reach, through each variant's leg geometry: at full stick, 259 of the Pico's 325 trot commands and 307 of its 325 crawl commands straightened a knee or folded a foot onto its hip. A forward trot at the app's settings keeps its whole stroke; sideways and turning full sticks, and the crawl, walk slower
- Runs the simulation, its training and the app's Training controller on the firmware's own walk for the Spot Pico (the MINI's stand height, stride, lift, 1 Hz cadence and command smoothing, from the same velocity-to-sticks map the Python client sends the robot, with the walk's joint speed cap, stop and reach bound) instead of a gait tuned apart from it, and turns the Training controller the way the firmware does
- Draws the 3D views (the simulation, the robot's pose and the animation preview) only on a frame that changed what they show, instead of every animation frame, so an idle page leaves the GPU alone (Hexapod 442b4b5)
- Updates the dependencies: the app to Vitest 5, TypeScript 6, ESLint 10, three.js 0.187 and nipplejs 1.0; the simulation to MuJoCo 3.14 (as the app), OpenCV 5 and torch 2.15; the firmware to led_strip 3 and, on the P4, ESP-IDF 5.5.6
- Starts the controller page's simulated robot in Walk instead of Deactivated, so the sticks move it at once; the real robot still starts deactivated
- Computes the walk and the leg kinematics in single precision, which the ESP32 has hardware for, instead of partly in software double precision (Hexapod 43e697e)
- Switches limp servos on one after another over 1.3 s, the hips first and the knees last, with the legs waiting in the rest pose, instead of driving all twelve from unknown angles at once, which pulls the servo supply down; the servo page's "all servos" and a servo board that lost its power start the same way (Hexapod 087d6db)
- Settings changed while the robot moves take effect at once and are written to flash when it stands still, since a flash write stops the control loop (Hexapod 2d9ad71)
- Updates nanopb to upstream's November 2026 master, for its decoder fixes (Hexapod 120152a)
- Moves the simulated robot of the Python client (`Robot("simulation")`) with the firmware's own motion code, built for the computer on first use, instead of Python copies of it: it now crawls, stands at the height asked for, rises from rest and lets go after a fall, and its joint targets match the firmware within 1 degree instead of 4; it needs a C++20 g++
- Moves the app's simulated robots with the firmware's own motion code, compiled to WebAssembly, instead of a TypeScript copy of it, and feeds it the tilt and gyro of the simulated body: they rise from rest, level themselves, hold a heading when asked to and let go after a fall; building or testing the app now needs Emscripten or its Docker image

### Fixed

- Fixes the odometry of a robot standing still turning and creeping by a hair each tick, a rounding left by the fused multiply-add the firmware is built to use
- Fixes a walk entered from stand, a stand from the walk and a stand after a clip easing the body toward the state's own height until the client sent its sticks again: the state taking over follows the last input from its first tick. In the sim-versus-real harness this made a stance foot of the virtual robot read as lifted when its sticks came a tick later, so its forward trot read 1.5 % fast in about half the runs under load
- Fixes the camera's stored settings never reaching the sensor at boot, and a camera settings write the sensor refuses, such as any sharpness or denoise on the OV2640, being stored as if it applied: the write is now refused with the reason, and a stored value the sensor refuses at boot is logged (Hexapod 502c5e6)
- Fixes a walk entered from stand, or switched to the other gait while it stands, snapping a foot into the air in one tick at up to 3,700 deg/s: it now starts at the start of the cycle, every foot down and no stroke left from the last walk
- Fixes a gait chosen while walking putting a swinging foot down in one tick, at up to 4,400 deg/s: the walk now stops on all four feet, takes the gait and walks on
- Fixes a trot chosen after the crawl walking with the crawl's body shift, which put the Spot Pico's feet out of reach: the trot now centres the body first
- Fixes the servo page's switch driving every servo back to the pose held before the robot was deactivated: the servos now wake limp and move only when the page sets a PWM, and the switch takes effect on the control task between servo writes
- Fixes the charts' faded fills, grids and axis colours, which named daisyUI 4 colours or faded the hex primary into an invalid colour
- Fixes a dialog that would not open after another one closed, such as the Wi-Fi scan after an info dialog: the dialogs now play their exit
- Fixes the sticks lagging over Bluetooth and USB, where every frame queued behind the one being written: the app now sends only the newest once a write completes, and a released stick's stop always
- Fixes an open camera stream holding the web server, which left the WebSocket's commands unread for as long as anyone watched: one task now sends each frame to up to three viewers, and a fourth is refused with 503; a frame in a format other than JPEG no longer leaks its converted copy, and the camera's 501 and 503 replies no longer go out as 200
- Fixes settings stored as zero bytes, every field at zero as an uncalibrated sensor's are, being replaced by the defaults on every boot
- Fixes a restart that could silently not happen when no internal RAM was left for the task that did it, as after an update on the Hexapod with its camera running: it now runs from a timer made at boot
- Fixes the robot's own download failing on a GitHub release asset, whose signed redirect URL did not fit the HTTP client's buffers
- Releases the camera on the S3 camera boards before the robot's own download, whose task could find no internal RAM for its stack with the camera running
- Fixes `record.py` saying it wrote a recording when the robot never answered: it now says nothing was written and leaves no empty file
- Fixes the robot's own download from a GitHub release asset running out of internal RAM in the TLS handshake with the asset's host: mbedTLS now allocates from PSRAM on the S3 and P4 builds
- Fixes a page that is opened a second time getting no live data, such as the animation status, because its stream was never asked for again
- Fixes the Python `Robot` API strafing the real robot right when asked to go left and turning it clockwise when asked to turn counter-clockwise
- Fixes the robot rebooting whenever the app connected on a board without PSRAM: every protocol message held the 16 KB file chunks inline, which left too little heap to answer the first request
- Fixes the link stalling for good under the app's IMU and status streams, when frames queued for a slow link took the heap the WiFi driver needed
- Fixes log lines from different tasks being spliced together on the serial port
- Fixes WebSocket clients timing out their keep-alive pings and waiting out every close, which the robot never answered
- Fixes the swing foot dropping onto its stance spot for one tick at the end of a swing
- Fixes a diagonal or turning stance ending about a millimetre in the air, so its foot jumped at the start of the swing
- Fixes the odometry's heading taking the gyro's sample at one point of each control tick, which aliased a yaw rate that ripples with the tick into the heading (in the simulation a 96 degree turn read from 2.6 degrees short to 2.4 long, by where the sample fell): it now takes the gyro's mean rate between the samples two ticks find, which the sensor task integrates over every read
- Fixes an input posted just after the control task read its clock counting as 49 days of silence, which stopped the walk for a moment and disarmed the dead-man stop
- Fixes goal moves started over USB serial or Bluetooth walking on when their client went away: a goal now ends when its client leaves any link or sends nothing for 2 s, which a closed USB serial port does not otherwise signal, and the Python client asks for the goal's status every half second while it waits
- Fixes goal moves reporting the target reached while the walk's stop still carried the robot on, 4.4 degrees past a 90 degree turn at full speed in the simulation, and curving off the line of a straight goal, 45 mm over a metre: a goal now judges where the walk's stop will leave the robot, slows over a zone its speed needs, holds a straight goal's heading and line, judges the pose once the walk has stood still and walks up to two corrective passes
- Fixes the Python client's goal turns adding up the walks' heading drift, so a square of goals did not close: each turn now aims at the heading the script's goals meant; a goal whose reply was lost or interrupted by Ctrl-C is now cancelled
- Fixes the wave tipping the Spot Pico towards its raised front left foot: it now shifts the body 20 mm back and 25 mm right before the foot lifts, instead of 10 mm each, which keeps the centre of mass 26 mm inside the three planted feet in the simulation instead of 9 mm
- Fixes a robot turned by hand while it stands learning the turn as its gyro's bias, which left the odometry's heading turning on its own afterwards (Hexapod 194428c)
- The start page no longer shows a saved robot as online when another robot answers at its old address
- Eases the legs up from the rest pose after any time deactivated: the first tick took the whole time since the last active one as its step, so the legs were sent to full standing height at once
- Fixes the simulated Yertle standing on a 2 cm ball centred on each foot point, 2 cm taller than the firmware set it and slipping as its shins turned: each generated robot's foot ball now rests on the firmware's foot point, and the shins' rough collision shapes no longer touch the floor
- Fixes the simulated Spot Micro and Yertle putting their feet up to 28 and 11 mm from where the firmware aimed them: their generated legs, taken from URDFs of other proportions (Spot Micro's hips 186 mm apart against the firmware's 207.5, Yertle's coxa 27 mm against 35), are now built to the firmware's dimensions
- Fixes the simulated Spot Micro's and Yertle's servos trailing the walk by about 50 ms, 6 to 7 degrees RMS, which set the swing feet down late and short: their damping is now the back-EMF of a servo at the MG92B's speed, which the firmware assumes for every variant, and they trail by about 12 ms as the Pico's do
- Fixes the Yertle model's shoulders missing in the hosted app: their mesh names hold a space, which the lookup in the browser's file cache did not decode
- Fixes a goal walked in the crawl timing out beside its target: it judged the body where the crawl's sway left it, up to 3 cm off the centre of its feet, and now counts it back there, where STAND brings it

## [0.3.0]

### Added

- Adds runtime feature flags: one firmware per board drives every variant and every combination of sensors [#174](https://github.com/runeharlyk/SpotMicroESP32-Leika/issues/174)
- Adds a first-connect step that asks for the robot's variant, and switches the variant live while the robot is deactivated
- Adds sensor detection at boot, and a Sensors page to disable a sensor that is wired but not mounted and to set the WS2812 strip's pin
- Adds support for the ESP32-P4, with a working camera stream
- Adds an ESP Web Tools flasher, tagged firmware releases and a CI build of every board
- Adds robot discovery by WebSocket probe, a saved robot list and a landing page built around connecting to a robot
- Adds a Web Bluetooth transport and a pairing card, behind a pluggable socket transport
- Adds a connection status indicator, a latency readout and a link dropdown to the status bar
- Adds a safe stop when the controller disconnects, a neutral command when its tab is backgrounded, and haptic feedback for stop and mode changes
- Adds ICM-20948 support and body-frame IMU orientation, with Madgwick fusion (except on the BNO055, which fuses on the chip) and gyro bias, mounting and compass calibration
- Adds a telemetry stream of every control tick, a recorder that writes it to a file, and a report that compares it with the simulation's assumptions
- Adds a MuJoCo residual-gait simulation that replaces the PyBullet one, managed with uv
- Adds a Python `Robot` API that drives the simulation and the real robot over its WebSocket
- Adds a joint model per hardware variant, a servo calibration page that draws each leg's expected pose, and an IMU levelling step on the calibrate button
- Adds `secrets.h` for WiFi and access point credentials, kept out of git
- Adds a heading chart
- Adds a CI workflow that tests the firmware's motion code on the host

### Changed

- Keeps the servos asleep and refuses every mode but Deactivated until the robot knows its variant
- Always embeds the web app in the firmware
- Migrates the firmware fully to ESP-IDF and replaces PsychicHttp with a native HTTP wrapper
- Replaces the yaw arc with rigid-body velocity composition in the firmware, the simulation and the web app
- Scales the gait duty factor with the commanded velocity
- Smooths body and gait commands with a critically damped filter, and limits each joint to the servos' speed instead of smoothing it
- Reads the MPU6050's raw accelerometer and gyro in SI units instead of its DMP
- Runs I2C scans and IMU calibration on the sensor task, and restarts the control loop's schedule after an overrun
- Starts the servo board asleep, so a reset no longer throws the legs to their last pose
- Makes the robot try the most recent WiFi network first and keeps the radio awake while connected
- Streams file downloads a chunk at a time

### Fixed

- Fixes the stand posture's roll and pitch signs, measured on the Pico
- Fixes the boot calibration seeing a still robot as moving
- Fixes the firmware build succeeding when the web app or the protos failed to build
- Fixes the sleep endpoint path and unreported failures on the system status page

### Removed

- Removes `esp32/features.ini`, the `USE_*` sensor flags and `EMBED_WEBAPP`
- Removes the sonar code, which needed the Arduino NewPing library and never compiled under ESP-IDF
- Removes the unused recovery mode, hook handlers, NTP settings, result service, service worker and the OBJ meshes behind the 3D view
- Removes the GitHub firmware download path, which had no firmware endpoint behind it

## [0.2.0]

### Added

- Implemented cumulative robot displacement in the visualization [#161](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/161)
- Adds gesture control [#157](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/157)
- Stand mode imu compensation [#155](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/155)

### Changed

- Protobuf replacement for JSON and MsgPack communication between Svelte and ESP32 [#164](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/164)
- Removed the used of Arduino strings [#160](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/160)

## [0.1.0]

### Added

- Adds gait planners [#75](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/75)
- Adds support for esp32-wroom-camera [#56](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/56)
- Servo Controller [#52](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/52)
- Embedded kinematic service [#50](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/50)
- Device specific service [#49](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/49)
- Documentation for getting up and running [#47](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/47)
- Camera streaming [#41](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/41)
- Api Service [#40](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/40)
- ESP32-SvelteKit template base [#38](https://github.com/runeharlyk/SpotMicroESP32-Leika/pull/38)

### Changed

[unreleased]: https://github.com/runeharlyk/SpotMicroESP32-Leika/
