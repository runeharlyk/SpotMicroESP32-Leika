// Host test of ota_session.h, built and run by test_host_programs.py.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <ota_session.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

// The next app slot, recording what the session did to it; each step can be made to fail.
struct FakeFlash : OtaFlash {
    uint32_t slot = 1024;
    bool beginOk = true, writeOk = true, endOk = true, activateOk = true;
    std::vector<uint8_t> written;
    int begins = 0, ends = 0, aborts = 0;
    bool open = false, active = false;

    uint32_t capacity() override { return slot; }
    bool begin() override {
        begins++;
        open = beginOk;
        written.clear();
        return beginOk;
    }
    bool write(const uint8_t *data, size_t size) override {
        if (!writeOk) return false;
        written.insert(written.end(), data, data + size);
        return true;
    }
    bool end() override {
        ends++;
        open = false;
        return endOk;
    }
    bool activate() override {
        active = activateOk;
        return activateOk;
    }
    void abort() override {
        aborts++;
        open = false;
    }
};

static const int APP = 7;
static const int OTHER = 8;
// An application image as far as the session looks: the image magic, then the app descriptor's magic after the image
// and segment headers, then some payload.
static const uint32_t SIZE = 400;
static constexpr char BOARD[] = "esp32-s3-n8r2";
static std::vector<uint8_t> appImage() {
    std::vector<uint8_t> image(SIZE);
    for (uint32_t i = 0; i < SIZE; i++) image[i] = static_cast<uint8_t>(i);
    image[0] = ota_image::IMAGE_MAGIC;
    for (int b = 0; b < 4; b++) image[ota_image::APP_DESC_OFFSET + b] = (ota_image::APP_DESC_MAGIC >> (8 * b)) & 0xFF;
    return image;
}
static const std::vector<uint8_t> IMAGE = appImage();
static const uint8_t *BYTES = IMAGE.data();

// The same image, naming the board it was built for.
static std::vector<uint8_t> imageFor(const char *board) {
    std::vector<uint8_t> image = appImage();
    const ota_image::BoardDescription description = ota_image::describe(board);
    std::memcpy(image.data() + ota_image::BOARD_DESC_OFFSET, &description, sizeof(description));
    return image;
}

static bool ok(OtaReply reply) { return reply.status == 200; }

static void aWholeImageIsWrittenAndSelected() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    CHECK(session.running());
    CHECK(ok(session.chunk(0, BYTES, 20, APP, 10)));
    CHECK(ok(session.chunk(1, BYTES + 20, SIZE - 20, APP, 20)));
    CHECK(ok(session.finish(APP)));
    CHECK(flash.written == IMAGE);
    CHECK(flash.ends == 1 && flash.active && flash.aborts == 0);
    CHECK(!session.running());
}

// Another board's firmware drives other pins: the robot would come back without its servos or sensors, or not at all.
static void anImageForAnotherBoardIsRefusedBeforeTheSlotIsWritten() {
    const std::vector<uint8_t> other = imageFor("esp32-wroom-camera"), own = imageFor(BOARD);
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    const OtaReply reply = session.chunk(0, other.data(), SIZE, APP, 0);
    CHECK(reply.status == 415 && std::strcmp(reply.reason, "The image is for another board") == 0);
    CHECK(flash.written.empty() && flash.aborts == 1 && !session.running());
    // A name that only starts like the robot's is another board's too.
    const std::vector<uint8_t> longer = imageFor("esp32-s3-n8r2-cam");
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    CHECK(session.chunk(0, longer.data(), SIZE, APP, 0).status == 415);

    // The name may arrive in pieces, as the robot's own download reads them.
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    CHECK(ok(session.chunk(0, own.data(), 300, APP, 0)));
    CHECK(ok(session.chunk(1, own.data() + 300, SIZE - 300, APP, 0)));
    CHECK(ok(session.finish(APP)));
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    CHECK(ok(session.chunk(0, other.data(), 300, APP, 0)));
    CHECK(session.chunk(1, other.data() + 300, SIZE - 300, APP, 0).status == 415);
}

static void onlyADeactivatedRobotIsUpdated() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    OtaReply reply = session.start(8, false, APP, 0);
    CHECK(reply.status == 409 && std::strcmp(reply.reason, "Deactivate first") == 0);
    CHECK(flash.begins == 0 && !session.running());
}

static void oneUpdateAtATime() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    CHECK(ok(session.start(SIZE, true, APP, 0)));
    CHECK(session.start(SIZE, true, OTHER, 0).status == 409);
    CHECK(flash.begins == 1);
    CHECK(session.chunk(0, BYTES, SIZE, OTHER, 0).status == 409);
    CHECK(session.finish(OTHER).status == 409);
    CHECK(flash.written.empty() && session.running());
}

static void anImageLargerThanTheSlotIsRefused() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    CHECK(session.start(flash.slot + 1, true, APP, 0).status == 413);
    CHECK(session.start(0, true, APP, 0).status == 413);
    CHECK(flash.begins == 0);
    flash.slot = 0;
    // 501 is the unknown request's alone, which the app reads as a build without the request.
    CHECK(session.start(SIZE, true, APP, 0).status == 507);
}

static void aSlotThatWillNotOpenFailsTheStart() {
    FakeFlash flash;
    flash.beginOk = false;
    OtaSession session(flash, BOARD);
    CHECK(session.start(SIZE, true, APP, 0).status == 500);
    CHECK(!session.running());
}

static void aGapAbortsAndTheBootImageStays() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.chunk(0, BYTES, SIZE / 2, APP, 0);
    OtaReply reply = session.chunk(2, BYTES + SIZE / 2, SIZE / 2, APP, 0);
    CHECK(reply.status == 400 && std::strcmp(reply.reason, "A chunk arrived out of order") == 0);
    CHECK(flash.aborts == 1 && !session.running() && !flash.active);
    CHECK(session.finish(APP).status == 409);
    CHECK(flash.ends == 0);
}

static void moreDataThanAnnouncedAborts() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE - 2, true, APP, 0);
    CHECK(session.chunk(0, BYTES, SIZE, APP, 0).status == 400);
    CHECK(flash.aborts == 1 && flash.written.empty() && !session.running());
}

static void aFailedWriteAborts() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    flash.writeOk = false;
    CHECK(session.chunk(0, BYTES, SIZE, APP, 0).status == 500);
    CHECK(flash.aborts == 1 && !session.running());
}

static void anIncompleteImageIsNotSelected() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.chunk(0, BYTES, SIZE / 2, APP, 0);
    CHECK(session.finish(APP).status == 400);
    CHECK(flash.aborts == 1 && flash.ends == 0 && !flash.active && !session.running());
}

static void aRejectedImageIsNotSelected() {
    FakeFlash flash;
    flash.endOk = false;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.chunk(0, BYTES, SIZE, APP, 0);
    CHECK(session.finish(APP).status == 422);
    CHECK(!flash.active && !session.running());
    // esp_ota_end releases its handle whatever it returns, so there is nothing left to abort.
    CHECK(flash.aborts == 0);
}

static void aBootPartitionThatWillNotSwitchIsReported() {
    FakeFlash flash;
    flash.activateOk = false;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.chunk(0, BYTES, SIZE, APP, 0);
    CHECK(session.finish(APP).status == 500);
    CHECK(!session.running());
}

static void theOwnerLeavingAborts() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.drop(OTHER);
    CHECK(session.running() && flash.aborts == 0);
    session.drop(APP);
    CHECK(!session.running() && flash.aborts == 1);
    session.drop(APP);
    CHECK(flash.aborts == 1);
}

static void silenceAbortsAfterTheTimeout() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 1000);
    session.chunk(0, BYTES, SIZE / 2, APP, 5000);
    session.expire(5000 + OtaSession::TIMEOUT_MS);
    CHECK(session.running());
    session.expire(5001 + OtaSession::TIMEOUT_MS);
    CHECK(!session.running() && flash.aborts == 1);
    CHECK(session.chunk(1, BYTES + SIZE / 2, SIZE / 2, APP, 0).status == 409);
}

static void aFactoryImageIsRefusedFromItsHead() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    std::vector<uint8_t> factory = IMAGE;
    factory[ota_image::APP_DESC_OFFSET] ^= 0xFF;
    session.start(SIZE, true, APP, 0);
    CHECK(ok(session.chunk(0, factory.data(), 20, APP, 0)));
    OtaReply reply = session.chunk(1, factory.data() + 20, SIZE - 20, APP, 0);
    CHECK(reply.status == 415);
    CHECK(flash.written.size() == 20 && flash.aborts == 1 && !session.running() && !flash.active);
}

static void anImageWithoutTheImageMagicIsRefused() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    std::vector<uint8_t> foreign = IMAGE;
    foreign[0] = 0x7F;
    session.start(SIZE, true, APP, 0);
    CHECK(session.chunk(0, foreign.data(), SIZE, APP, 0).status == 415);
    CHECK(flash.written.empty() && flash.aborts == 1);
}

static void anImageTooSmallToHoldAHeadIsRefusedAtTheStart() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    CHECK(session.start(ota_image::HEAD_SIZE - 1, true, APP, 0).status == 415);
    CHECK(flash.begins == 0 && !session.running());
}

static void anAbortedUpdateCanBeStartedAgain() {
    FakeFlash flash;
    OtaSession session(flash, BOARD);
    session.start(SIZE, true, APP, 0);
    session.drop(APP);
    CHECK(ok(session.start(SIZE, true, OTHER, 0)));
    CHECK(ok(session.chunk(0, BYTES, SIZE, OTHER, 0)));
    CHECK(ok(session.finish(OTHER)));
    CHECK(flash.written == IMAGE && flash.active);
}

int main() {
    anImageForAnotherBoardIsRefusedBeforeTheSlotIsWritten();
    aWholeImageIsWrittenAndSelected();
    onlyADeactivatedRobotIsUpdated();
    oneUpdateAtATime();
    anImageLargerThanTheSlotIsRefused();
    aSlotThatWillNotOpenFailsTheStart();
    aGapAbortsAndTheBootImageStays();
    moreDataThanAnnouncedAborts();
    aFailedWriteAborts();
    anIncompleteImageIsNotSelected();
    aRejectedImageIsNotSelected();
    aBootPartitionThatWillNotSwitchIsReported();
    theOwnerLeavingAborts();
    silenceAbortsAfterTheTimeout();
    aFactoryImageIsRefusedFromItsHead();
    anImageWithoutTheImageMagicIsRefused();
    anImageTooSmallToHoldAHeadIsRefusedAtTheStart();
    anAbortedUpdateCanBeStartedAgain();
    if (failures) std::printf("%d check(s) failed\n", failures);
    return failures ? 1 : 0;
}
