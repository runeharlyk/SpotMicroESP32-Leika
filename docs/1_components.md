# Components

Spot is comprised of a 3D-printed body, some hardware, and a list of electronic components.

## Hardware

Spot is 3D-printed and is a combination of different Spot Micro designs, with some minor modifications.
The original design was developed by KDY0523.

- [robjk reinforced shoulder remix](https://www.thingiverse.com/thing:4937631)
- [Kooba SpotMicroESP32 remix](https://www.thingiverse.com/thing:4559827)
- [KDY0532 original design](https://www.thingiverse.com/thing:3445283)

The 3D prints are assembled with some additional non-printable components:

- 84x M2x8 screws + M2 nuts
- 92x M3x8 screws + M3 nuts
- 64x M3x20 screws + M3 nuts
- 12x 625ZZ ball bearings

## Electronics

These are the electronics I used for mine, and they can easily be swapped to suit your Spot's needs.

| Component                 | Specification                 | Required | Recommendation                                                                                          |
| ------------------------- | ----------------------------- | -------- | ------------------------------------------------------------------------------------------------------- |
| ESP32                     | Brain                         | Yes      | ESP32-S3 (N8R8) with a camera.                                                                          |
| OV2640 or OV5640          | Camera                        | No       | 120-160 degrees. The ESP32-P4 build uses an OV5647 on its MIPI CSI port                           |
| PCA9685                   | Servo board                   | Yes      | Add thicker solder traces                                                                               |
| 12x Servo motors          | Actuators                     | Yes      | 20kg-35kg with high speed. If they are rated for your battery voltage you can skip the step down module |
| IMU                       | ICM-20948, BNO055 or MPU6050  | No       | Detected at boot; the first that answers, in this order, is used. The BNO055 and ICM-20948 include a compass |
| HMC5883                   | Magnetometer                  | No       | A separate compass for an IMU without one. The GY-87 includes it                                        |
| PAJ7620U2                 | Gesture sensor                | No       | For interaction capabilities                                                                            |
| Power switch              | Main power switch             | Yes      |                                                                                                         |
| Power button w/ led       | Mode switch controller        | No       | The firmware does not read a button. Modes are switched from the web app                                |
| BMP180                    | Barometer                     | No       | Detected at boot. Reports pressure, temperature and altitude over I2C                                   |
| INA219                    | Servo rail voltage and current | No      | In the servo supply's positive line. Tie A0 high for 0x41, as 0x40 is the PCA9685's; set the address, the shunt and a low-battery cut-off on the Sensors page |
| 2x HC-SR04                | Ultrasonic distance sensors   | No       | Enable each and set its trigger and echo pins on the Sensors page. The echo is 5 V: put a divider on it, such as 1 kOhm to the pin and 2 kOhm from the pin to ground |
| WS2812 strip              | Status LEDs                   | No       | The firmware drives 13 LEDs; enable it and set its pin on the Sensors page, by default the board's `WS2812_PIN` |
| LM2596 or XL4015          | DC-DC Stepdown Module         | Yes      | Should be set a 5V for the ESP32 and peripherals                                                        |
| 0.96" SD1306              | OLED display                  | No       | The firmware has no display driver                                                                      |
| SZBK07                    | 20A DC-DC Buck Converter      | No       | Stepdown to servo voltage. If you select servos rated for you battery voltage, you don't need this.     |
| 7.6-8.4V Battery          | Battery                       | No       | Im using 4x 18650 in 2s2p configuration, but other people have 2s LiPos.                                |
| 4x Servo extension cables | Servo extension cables        | Yes      | You can either buy them or make them with a couple or headers and some cable.                           |

On the standard Leika, the MG996R is the minimum servo, and the CLS6336HV is highly recommended.
The Leika Mini (the Pico) uses MG92B servos.

I recommend getting an ESP32-S3 with a camera, allowing for more computation and imaging capabilities.

It means a more responsive robot as it's faster at doing sensor fusion, calculating kinematics and gait planning, and networking.

### How strong the servos need to be

In a step, one foot carries up to half of the robot.
In the default stand (body height 148 mm, each foot straight below its femur joint) the knee is 92 mm away from the foot, seen from above, so the knee servo has to hold half of the robot's weight times 9.2 cm.
The table counts with the 2 kg of the [specifications](spot.md), battery included, for a robot with MG996R, and adds the extra weight of the other servos.

| 12x         | Strength           | Tested or inferred                                                                                          | Robot   | Needed   | Strength / needed |
| ----------- | ------------------ | ----------------------------------------------------------------------------------------------------------- | ------- | -------- | ----------------- |
| MG996R      | 9.8 kg cm at 6 V   | Inferred from the MG995, which has the same data sheet: three tests, [9.8][rc1], [8.3 and 10.1][rm]          | 2.00 kg | 9.2 kg cm | 1.1               |
| DS3218      | 17 kg cm at 6.8 V  | Tested on this servo, two copies: [15.4][rc1] and [18.7][rc4]                                               | 2.06 kg | 9.4 kg cm | 1.8               |
| CLS6336HV   | 29.5 kg cm at 7.4 V | Inferred: the CLS6327HV of the same maker gave [83%][gg] of its listing, and the CLS6336HV is listed with [35.6][jx] | 2.10 kg | 9.6 kg cm | 3.1               |

The MG996R is the minimum because it can just hold the robot, but it has almost no margin left for walking.
About 3 times is the recommendation, not the minimum.
It is a rule of thumb: the sum is for standing still, a foot that is 60 mm ahead of its joint is already 112 mm away from the knee, and a hobby servo that holds more than about a third of its stall torque for long gets hot.
The body height matters too: at the lowest one the knee is 105 mm away from the foot, at the highest 66 mm.

[rc1]: https://www.rockcrawler.de/thread/44471-der-servo-test-thread-ist-den-werksangaben-zu-trauen/
[rc4]: https://www.rockcrawler.de/thread/44471-der-servo-test-thread-ist-den-werksangaben-zu-trauen/?pageNo=4
[rm]: https://www.robot-maker.com/forum/topic/11846-un-banc-de-test-de-couple-moteurservo/page-6
[gg]: https://groups.google.com/g/stanford-quadrupeds/c/WUP19JcmwEQ
[jx]: http://www.jx-servo.com/en/Product/EC/480.html

## Boards

The PlatformIO environments in `platformio.ini` define which board and I2C pins the firmware is built for.

| Environment         | Board                                    | Camera                    | I2C (SDA, SCL) |
| ------------------- | ---------------------------------------- | ------------------------- | -------------- |
| `esp32-camera`      | ESP32-CAM (AI Thinker)                   | DVP                       | 14, 15         |
| `esp32-wroom-camera`| ESP32-S3-DevKitC-1, 8 MB flash and PSRAM | DVP, ESP32-S3-EYE pinout  | 47, 21         |
| `esp32-s3-n8r2`     | ESP32-S3 N8R2: 8 MB flash, 2 MB quad PSRAM | DVP, ESP32-S3-EYE pinout | 47, 21         |
| `seeed-xiao-esp32s3`| Seeed XIAO ESP32S3                       | DVP                       | 5, 6           |
| `esp32dev`          | ESP32 dev board                          | None                      | 21, 22         |
| `esp32-p4`          | ESP32-P4                                 | MIPI CSI (OV5647)         | 7, 8           |
