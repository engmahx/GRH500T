/**
 * avi_player.h — Minimal AVI MJPEG parser for ESP32-P4.
 *
 * Streams MJPEG frames from an AVI file on SD card.
 * Does NOT load the entire file — reads one frame at a time.
 */
#ifndef AVI_PLAYER_H
#define AVI_PLAYER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef struct {
    int      fd;             // open file descriptor
    uint32_t movi_offset;    // byte offset of first frame chunk inside 'movi'
    uint32_t movi_end;       // byte offset of end of 'movi' list
    uint32_t frame_count;    // total frames (from header, 0 if unknown)
    uint32_t width;
    uint32_t height;
    uint32_t us_per_frame;   // microseconds per frame (from header)
    uint32_t current_frame;  // current frame index
} avi_handle_t;

/**
 * Open an AVI file and parse its header.
 * Returns true on success. Handle must be closed with avi_close().
 */
bool avi_open(avi_handle_t *h, const char *path);

/**
 * Read the next compressed JPEG frame into buf.
 * Returns the number of bytes read, or 0 on EOF / error.
 * On EOF, call avi_rewind() to loop.
 */
size_t avi_read_frame(avi_handle_t *h, uint8_t *buf, size_t buf_size);

/**
 * Rewind to the first frame (for looping).
 */
void avi_rewind(avi_handle_t *h);

/**
 * Close the AVI file.
 */
void avi_close(avi_handle_t *h);

#endif // AVI_PLAYER_H
