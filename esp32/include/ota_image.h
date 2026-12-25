#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// What the start of an application image looks like (ESP-IDF app image format): the image header's
// 0xE9, then esp_app_desc_t right after the 24-byte image header and the first 8-byte segment header, then the
// description of its board, the custom structure ESP-IDF leaves a place for there.
// A factory image also starts with 0xE9 -- its bootloader -- but carries no app descriptor there, and
// written into an app slot it would only boot into a rollback.
namespace ota_image {

struct BoardDescription {
    uint32_t magic;
    char board[28];  // the PlatformIO env
};

constexpr size_t APP_DESC_OFFSET = 24 + 8;
constexpr size_t APP_DESC_SIZE = 256;
constexpr size_t BOARD_DESC_OFFSET = APP_DESC_OFFSET + APP_DESC_SIZE;
constexpr size_t HEAD_SIZE = BOARD_DESC_OFFSET + sizeof(BoardDescription);
constexpr uint8_t IMAGE_MAGIC = 0xE9;
constexpr uint32_t APP_DESC_MAGIC = 0xABCD5432;
constexpr uint32_t BOARD_DESC_MAGIC = 0x44424B4C;  // "LKBD", also read by esp32/scripts/image_board.py

constexpr BoardDescription describe(const char *board) {
    BoardDescription description {BOARD_DESC_MAGIC, {}};
    for (size_t i = 0; board[i]; i++) description.board[i] = board[i];
    return description;
}

inline bool isAppImage(const uint8_t (&head)[HEAD_SIZE]) {
    uint32_t magic;
    std::memcpy(&magic, head + APP_DESC_OFFSET, sizeof(magic));
    return head[0] == IMAGE_MAGIC && magic == APP_DESC_MAGIC;
}

/** Whether an app image names a board other than `board`; one from before images named theirs names none. */
inline bool isForAnotherBoard(const uint8_t (&head)[HEAD_SIZE], const char *board) {
    BoardDescription description;
    std::memcpy(&description, head + BOARD_DESC_OFFSET, sizeof(description));
    return description.magic == BOARD_DESC_MAGIC &&
           std::strncmp(description.board, board, sizeof(description.board)) != 0;
}

}  // namespace ota_image
