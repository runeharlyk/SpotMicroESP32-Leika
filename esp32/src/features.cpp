#include <features.h>
#include <communication/webserver.h>
#include <settings/placeholders.h>
#include <esp_app_desc.h>
#include <soc/soc_caps.h>

namespace feature_service {

static_assert(sizeof(esp_app_desc_t) == ota_image::APP_DESC_SIZE);

// ESP-IDF's linker script puts this section right behind esp_app_desc_t, and drops it unless something refers to it:
// main.cpp's OtaSession does, and merge_firmware.py checks the image.
const __attribute__((section(".rodata_custom_desc"))) ota_image::BoardDescription BOARD_DESCRIPTION =
    ota_image::describe(BUILD_TARGET);

// The app reads the env out of an image file behind this marker, so the build target it is told is taken from here.
static const char BUILD_TARGET_MARKER[] = "LEIKA_ENV=" BUILD_TARGET;

const char *buildTarget() { return BUILD_TARGET_MARKER + sizeof("LEIKA_ENV=") - 1; }

void printFeatureConfiguration() {
    ESP_LOGI("Features", "Firmware version: %s, name: %s, target: %s, camera: %s", APP_VERSION, APP_NAME, buildTarget(),
             USE_CAMERA ? "built in" : "none");
}

// The whole 32-byte hash from the app description, which esp_app_get_elf_sha256() would cut to
// CONFIG_APP_RETRIEVE_LEN_ELF_SHA digits; the app compares it with the image file's to tell an update from a rollback.
static void runningElfSha256(char (&out)[65]) {
    const uint8_t *sha = esp_app_get_description()->app_elf_sha256;
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", sha[i]);
}

void features_request(const RuntimeFeatures &features, socket_message_FeaturesDataResponse &fd_res) {
    const SensorStatus &sensors = features.sensors;
    fd_res.camera = features.cameraActive;
    fd_res.camera_detected = features.cameraDetected;
    fd_res.imu = sensors.imuActive;
    fd_res.imu_detected = sensors.imuDetected;
    fd_res.mag = sensors.magActive;
    fd_res.mag_detected = sensors.magDetected;
    fd_res.bmp = sensors.bmpActive;
    fd_res.bmp_detected = sensors.bmpDetected;
    fd_res.gesture = sensors.gestureActive;
    fd_res.gesture_detected = sensors.gestureDetected;
    fd_res.sonar = sensors.sonarActive;
    fd_res.power = sensors.powerActive;
    fd_res.power_detected = sensors.powerDetected;
    fd_res.servo = features.servoDetected;
    fd_res.servo_detected = features.servoDetected;
    fd_res.has_servos_calibrated = true;
    fd_res.servos_calibrated = features.servosCalibrated;
    fd_res.ws2812 = features.ws2812;
#if SOC_WIFI_SUPPORTED
    fd_res.espnow_controller_supported = true;
#else
    fd_res.espnow_controller_supported = false;  // the P4 has no radio of its own, so no ESP-NOW
#endif
    fd_res.walk_nn = features.walkNN;
    fd_res.ota_download = USE_OTA_DOWNLOAD;
    fd_res.settings_topics = true;
    fd_res.mdns = true;
    fd_res.embed_www = true;
    fd_res.firmware_version = const_cast<char *>(APP_VERSION);
    fd_res.firmware_name = const_cast<char *>(APP_NAME);
    fd_res.firmware_built_target = const_cast<char *>(buildTarget());
    runningElfSha256(fd_res.firmware_elf_sha256);
    fd_res.variant = const_cast<char *>(variantName(features.variant));
    fd_res.device_id = const_cast<char *>(deviceId().c_str());
    strncpy(fd_res.robot_name, features.robotName, sizeof(fd_res.robot_name) - 1);
    strncpy(fd_res.hostname, features.hostname, sizeof(fd_res.hostname) - 1);
}

} // namespace feature_service
