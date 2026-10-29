// Host test of the gait settings (settings/gait_settings.h) and their service (gait_settings_service.h): validation,
// the variant's defaults, the file, and the state topic main.cpp serves them as. Built and run by test_host_programs.py
// in a scratch directory.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include "fake_link.h"
#include <gait_settings_service.h>
#include <settings/settings_topic.h>
#include <variant.h>

namespace FileSystem {
bool mkdirRecursive(const char *path) { return std::filesystem::create_directories(path); }
// Replaces an existing destination, as LittleFS does; the Windows C runtime's rename refuses to.
bool replaceFile(const char *from, const char *to) {
    std::error_code error;
    std::filesystem::rename(from, to, error);
    return !error;
}
} // namespace FileSystem

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

namespace {

const char *FILE_PATH = "config/gaitSettings.pb";
const KinConfig &SPOT = KIN_CONFIG_SPOTMICRO_ESP32, &PICO = KIN_CONFIG_SPOTMICRO_ESP32_MINI;

GaitSettings withTrot(float stride, float standRatio, float cadence) {
    GaitSettings settings = api_GaitSettings_init_zero;
    settings.has_trot = true;
    settings.trot = {stride, standRatio, cadence};
    return settings;
}

GaitSettings withCrawl(float stride, float standRatio, float cadence) {
    GaitSettings settings = api_GaitSettings_init_zero;
    settings.has_crawl = true;
    settings.crawl = {stride, standRatio, cadence};
    return settings;
}

GaitSettings read(GaitSettingsService &service) {
    GaitSettings settings;
    service.protoHandler.read(settings);
    return settings;
}

bool refusedAs(const GaitSettings &settings, const char *reason) {
    const char *refusal = GaitSettings_refusal(settings);
    return refusal && std::strcmp(refusal, reason) == 0;
}

} // namespace

// A write is refused whole, with the reason, when a field is outside what its gait walks; 0, the variant's default, and
// each range's ends pass.
static void aValueOutsideItsGaitsRangeIsRefusedWithTheReason() {
    CHECK(!GaitSettings_refusal(withTrot(0, 0, 0)));
    CHECK(!GaitSettings_refusal(withTrot(0.2f, 0.5f, 0.25f)));
    CHECK(!GaitSettings_refusal(withTrot(1, 0.9f, 6)));
    CHECK(!GaitSettings_refusal(withCrawl(0.2f, 0.8f, 0.25f)));
    CHECK(!GaitSettings_refusal(withCrawl(1, 0.95f, 6)));
    CHECK(refusedAs(withTrot(1.1f, 0, 0), "Trot stride must be 0.2 to 1"));
    CHECK(refusedAs(withTrot(0.1f, 0, 0), "Trot stride must be 0.2 to 1"));
    CHECK(refusedAs(withTrot(NAN, 0, 0), "Trot stride must be 0.2 to 1"));
    CHECK(refusedAs(withTrot(0, 0.45f, 0), "Trot stand ratio must be 0.5 to 0.9"));
    CHECK(refusedAs(withTrot(0, 0.95f, 0), "Trot stand ratio must be 0.5 to 0.9"));
    CHECK(refusedAs(withTrot(0, 0, 7), "Trot cadence must be 0.25 to 6 cycles/s"));
    CHECK(refusedAs(withTrot(0, 0, -1), "Trot cadence must be 0.25 to 6 cycles/s"));
    // The crawl's duty leaves every foot down between two swings: at 0.75 the swings touch.
    CHECK(refusedAs(withCrawl(0, 0.75f, 0), "Crawl stand ratio must be 0.8 to 0.95"));
    CHECK(refusedAs(withCrawl(0, 0, INFINITY), "Crawl cadence must be 0.25 to 6 cycles/s"));

    std::filesystem::remove_all("config");
    GaitSettingsService service(FILE_PATH);
    service.begin();
    service.useConfig(&PICO);
    CHECK(service.protoHandler.update(withTrot(0, 0.3f, 0)) == StateUpdateResult::ERROR);
    CHECK(read(service).trot.stand_ratio == TROT_DUTY);
}

// A client reads every field as the gait walks it on the active variant: the stored value, or the variant's default.
// The full-size robot steps shorter than the Pico by default, and a variant chosen later brings its own defaults.
static void aClientReadsTheVariantsDefaultsWhereNothingIsTuned() {
    std::filesystem::remove_all("config");
    GaitSettingsService service(FILE_PATH);
    service.begin();
    service.useConfig(&SPOT);
    const GaitSettings spot = read(service);
    CHECK(spot.has_trot && spot.has_crawl);
    CHECK(spot.trot.stride == WalkState::defaultTuning(WALK_GAIT::TROT, SPOT).stride);
    CHECK(spot.trot.stride < 0.75f);
    CHECK(spot.trot.stand_ratio == TROT_DUTY && spot.trot.cadence == TROT_CADENCE);
    CHECK(spot.crawl.stand_ratio == CRAWL_DUTY && spot.crawl.cadence == CRAWL_CADENCE);
    service.useConfig(&PICO);
    CHECK(read(service).trot.stride == 1);
    service.useConfig(nullptr);
    CHECK(read(service).trot.stride == 0);
}

// A write stores what differs from the active variant's default and 0 for the rest, so a field written back as read
// follows the variant, and a write of 0 returns a tuned field to it. A gait the write leaves out keeps what is stored.
static void aWriteStoresOnlyWhatDiffersFromTheVariantsDefault() {
    std::filesystem::remove_all("config");
    GaitSettingsService service(FILE_PATH);
    service.begin();
    service.useConfig(&PICO);
    GaitSettings asRead = read(service);
    asRead.trot.cadence = 3;
    CHECK(service.protoHandler.update(asRead) == StateUpdateResult::CHANGED);
    std::array<GaitTuning, 2> stored = service.tunings();
    CHECK(stored[0].stride == 0 && stored[0].stand_ratio == 0 && stored[0].cadence == 3);
    CHECK(stored[1].stride == 0 && stored[1].stand_ratio == 0 && stored[1].cadence == 0);

    service.useConfig(&SPOT);
    CHECK(read(service).trot.stride == WalkState::defaultTuning(WALK_GAIT::TROT, SPOT).stride);
    CHECK(read(service).trot.cadence == 3);

    CHECK(service.protoHandler.update(withCrawl(0.5f, 0.9f, 0)) == StateUpdateResult::CHANGED);
    stored = service.tunings();
    CHECK(stored[0].cadence == 3);
    CHECK(stored[1].stride == 0.5f && stored[1].stand_ratio == 0.9f && stored[1].cadence == 0);
    CHECK(service.protoHandler.update(withTrot(0, 0, 0)) == StateUpdateResult::CHANGED);
    CHECK(service.tunings()[0].cadence == 0);
    CHECK(read(service).trot.cadence == TROT_CADENCE);
    CHECK(service.protoHandler.update(withTrot(0, 0, 0)) == StateUpdateResult::UNCHANGED);
}

// The settings are the robot's: stored in their file, they come back after a restart. A file that holds a value out of
// range, from a hand or a firmware with other ranges, is kept aside and the defaults load instead.
static void theSettingsSurviveARestartAndABadFileGivesTheDefaults() {
    std::filesystem::remove_all("config");
    {
        GaitSettingsService service(FILE_PATH);
        service.begin();
        service.useConfig(&PICO);
        CHECK(service.protoHandler.update(withTrot(0.6f, 0.65f, 2.5f)) == StateUpdateResult::CHANGED);
    }
    {
        GaitSettingsService restarted(FILE_PATH);
        restarted.begin();
        restarted.useConfig(&PICO);
        const GaitSettings settings = read(restarted);
        CHECK(settings.trot.stride == 0.6f && settings.trot.stand_ratio == 0.65f && settings.trot.cadence == 2.5f);
        CHECK(settings.crawl.cadence == CRAWL_CADENCE);
    }

    GaitSettings bad = withTrot(0, 0.99f, 0);
    std::vector<uint8_t> bytes(api_GaitSettings_size);
    pb_ostream_t stream = pb_ostream_from_buffer(bytes.data(), bytes.size());
    CHECK(pb_encode(&stream, api_GaitSettings_fields, &bad));
    std::ofstream(FILE_PATH, std::ios::binary)
        .write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(stream.bytes_written));
    GaitSettingsService loaded(FILE_PATH);
    loaded.begin();
    loaded.useConfig(&PICO);
    CHECK(read(loaded).trot.stand_ratio == TROT_DUTY);
    CHECK(std::filesystem::exists(std::string(FILE_PATH) + ".bak"));
}

// As main.cpp serves them: a subscribe is answered with the settings as a client reads them, then the ack, and a stored
// change is pushed to every subscriber; a write that stores nothing new pushes nothing.
static void theTopicAnswersWithTheSettingsAndPushesAChange() {
    std::filesystem::remove_all("config");
    static GaitSettingsService service(FILE_PATH);
    service.begin();
    service.useConfig(&SPOT);
    static SettingsTopic<api_GaitSettings> topic {service.protoHandler};
    constexpr int32_t TAG = socket_message_Message_stored_gait_settings_tag;
    static constexpr Topic TOPICS[] = {{TAG, TopicKind::STATE, [](SnapshotSink &sink) { topic.snapshot(sink); }}};
    CHECK(isStateTopic(TAG));
    FakeLink link(TOPICS);
    service.addUpdateHandler([&link](const std::string &) { link.push(TAG); });

    link.subscribeTo(TAG, 3);
    std::vector<Frame> frames = link.to(3);
    CHECK(frames.size() == 2);
    if (frames.size() != 2) return;
    CHECK(frames[0].message.which_message == TAG);
    const GaitSettings &sent = frames[0].message.message.stored_gait_settings;
    CHECK(sent.trot.stride == WalkState::defaultTuning(WALK_GAIT::TROT, SPOT).stride);
    CHECK(sent.trot.cadence == TROT_CADENCE);
    CHECK(frames[1].message.which_message == socket_message_Message_sub_notif_tag);

    link.forget();
    CHECK(service.protoHandler.update(read(service)) == StateUpdateResult::UNCHANGED);
    CHECK(link.sentCount() == 0);
    CHECK(service.protoHandler.update(withTrot(0, 0.6f, 0)) == StateUpdateResult::CHANGED);
    frames = link.to(3);
    CHECK(frames.size() == 1);
    if (!frames.empty()) CHECK(frames[0].message.message.stored_gait_settings.trot.stand_ratio == 0.6f);
}

int main() {
    aValueOutsideItsGaitsRangeIsRefusedWithTheReason();
    aClientReadsTheVariantsDefaultsWhereNothingIsTuned();
    aWriteStoresOnlyWhatDiffersFromTheVariantsDefault();
    theSettingsSurviveARestartAndABadFileGivesTheDefaults();
    theTopicAnswersWithTheSettingsAndPushesAChange();
    std::filesystem::remove_all("config");
    if (failures) std::printf("%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
