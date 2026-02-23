/**
 * avi_player.c — Minimal AVI RIFF container parser for MJPEG streams.
 *
 * Parses just enough of the AVI header to locate the 'movi' list,
 * then streams '00dc' (compressed video) chunks one at a time.
 *
 * AVI RIFF structure (simplified):
 *   RIFF 'AVI '
 *     LIST 'hdrl'
 *       'avih' — main AVI header (frame rate, frame count)
 *       LIST 'strl'
 *         'strh' — stream header
 *         'strf' — stream format
 *     LIST 'movi'
 *       '00dc' [size] [JPEG data]   ← we read these
 *       '00dc' [size] [JPEG data]
 *       ...
 */

#include "avi_player.h"
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include "esp_log.h"

static const char *TAG = "AVI";

// ── Helpers ──────────────────────────────────────────────────────────────────

static bool read_exact(int fd, void *buf, size_t n)
{
    uint8_t *p = (uint8_t *)buf;
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r <= 0) return false;
        p += r;
        n -= (size_t)r;
    }
    return true;
}

static uint32_t read_le32(int fd)
{
    uint8_t b[4];
    if (!read_exact(fd, b, 4)) return 0;
    return b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24);
}

static uint32_t read_fourcc(int fd)
{
    uint32_t v;
    if (!read_exact(fd, &v, 4)) return 0;
    return v;
}

#define FOURCC(a,b,c,d) \
    ((uint32_t)(a) | ((uint32_t)(b)<<8) | ((uint32_t)(c)<<16) | ((uint32_t)(d)<<24))

static void log_fourcc(const char *prefix, uint32_t cc)
{
    char s[5] = {
        (char)(cc & 0xFF),
        (char)((cc >> 8) & 0xFF),
        (char)((cc >> 16) & 0xFF),
        (char)((cc >> 24) & 0xFF),
        0
    };
    ESP_LOGI(TAG, "%s fourcc='%s' (0x%08lx)", prefix, s, (unsigned long)cc);
}

// ── avi_open ─────────────────────────────────────────────────────────────────

bool avi_open(avi_handle_t *h, const char *path)
{
    memset(h, 0, sizeof(*h));
    h->fd = -1;

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        ESP_LOGE(TAG, "open: %s", path);
        return false;
    }
    h->fd = fd;

    // ── RIFF header ──────────────────────────────────────────────────────
    if (read_fourcc(fd) != FOURCC('R','I','F','F')) {
        ESP_LOGE(TAG, "Not a RIFF file"); goto fail;
    }
    uint32_t riff_size = read_le32(fd);
    ESP_LOGI(TAG, "RIFF size: %lu", (unsigned long)riff_size);
    if (read_fourcc(fd) != FOURCC('A','V','I',' ')) {
        ESP_LOGE(TAG, "Not an AVI file"); goto fail;
    }

    // ── Scan top-level chunks to find hdrl and movi ──────────────────────
    bool found_movi = false;

    while (1) {
        off_t chunk_pos = lseek(fd, 0, SEEK_CUR);
        uint32_t ck_id   = read_fourcc(fd);
        uint32_t ck_size = read_le32(fd);
        if (ck_id == 0 && ck_size == 0) break;

        log_fourcc("Top chunk:", ck_id);
        ESP_LOGI(TAG, "  size=%lu at offset %ld",
                 (unsigned long)ck_size, (long)chunk_pos);

        if (ck_id == FOURCC('L','I','S','T')) {
            uint32_t list_type = read_fourcc(fd);
            log_fourcc("  LIST type:", list_type);

            if (list_type == FOURCC('h','d','r','l')) {
                // Parse avih inside hdrl
                uint32_t sub_id   = read_fourcc(fd);
                uint32_t sub_size = read_le32(fd);
                if (sub_id == FOURCC('a','v','i','h') && sub_size >= 40) {
                    h->us_per_frame = read_le32(fd);
                    read_le32(fd);  // dwMaxBytesPerSec
                    read_le32(fd);  // dwPaddingGranularity
                    read_le32(fd);  // dwFlags
                    h->frame_count = read_le32(fd);
                    read_le32(fd);  // dwInitialFrames
                    read_le32(fd);  // dwStreams
                    read_le32(fd);  // dwSuggestedBufferSize
                    h->width  = read_le32(fd);
                    h->height = read_le32(fd);
                    ESP_LOGI(TAG, "AVI: %lux%lu, %lu frames, %lu us/frame (%.1f fps)",
                             (unsigned long)h->width, (unsigned long)h->height,
                             (unsigned long)h->frame_count,
                             (unsigned long)h->us_per_frame,
                             h->us_per_frame > 0 ? 1000000.0f / h->us_per_frame : 0.0f);
                }
            } else if (list_type == FOURCC('m','o','v','i')) {
                // movi data starts right after 'movi' fourcc
                h->movi_offset = (uint32_t)lseek(fd, 0, SEEK_CUR);
                // chunk_pos + 8 (header) + ck_size = end of LIST
                h->movi_end    = (uint32_t)chunk_pos + 8 + ck_size;
                found_movi = true;
                ESP_LOGI(TAG, "movi: data_start=%lu  data_end=%lu  (%lu bytes of frames)",
                         (unsigned long)h->movi_offset,
                         (unsigned long)h->movi_end,
                         (unsigned long)(h->movi_end - h->movi_offset));
                break;
            }
        }

        // Skip to next top-level chunk: chunk_pos + 8 (header) + padded size
        uint32_t padded = (ck_size + 1) & ~1u;
        lseek(fd, chunk_pos + 8 + padded, SEEK_SET);
    }

    if (!found_movi) {
        ESP_LOGE(TAG, "'movi' list not found"); goto fail;
    }

    h->current_frame = 0;
    return true;

fail:
    close(fd);
    h->fd = -1;
    return false;
}

// ── avi_read_frame ───────────────────────────────────────────────────────────

size_t avi_read_frame(avi_handle_t *h, uint8_t *buf, size_t buf_size)
{
    if (h->fd < 0) return 0;

    int attempts = 0;
    while (attempts++ < 100) {   // safety limit
        off_t chunk_pos = lseek(h->fd, 0, SEEK_CUR);
        if ((uint32_t)chunk_pos >= h->movi_end) {
            ESP_LOGI(TAG, "read_frame: EOF at pos %ld (movi_end=%lu)",
                     (long)chunk_pos, (unsigned long)h->movi_end);
            return 0;
        }

        uint32_t ck_id   = read_fourcc(h->fd);
        uint32_t ck_size = read_le32(h->fd);

        if (ck_id == 0 && ck_size == 0) {
            ESP_LOGW(TAG, "read_frame: null chunk at pos %ld", (long)chunk_pos);
            return 0;
        }

        // LIST sublists inside movi (e.g. 'rec ') — descend into them
        if (ck_id == FOURCC('L','I','S','T')) {
            // Skip the 4-byte list type, descend into content
            read_fourcc(h->fd);
            continue;
        }

        // Check if this is a compressed video chunk (xxdc)
        uint8_t *id = (uint8_t *)&ck_id;
        bool is_video = (id[2] == 'd' && id[3] == 'c');

        if (is_video && ck_size > 0) {
            if (ck_size > buf_size) {
                ESP_LOGW(TAG, "Frame too large: %lu > %lu",
                         (unsigned long)ck_size, (unsigned long)buf_size);
                // Skip to next chunk using absolute seek
                off_t next = chunk_pos + 8 + ((ck_size + 1u) & ~1u);
                lseek(h->fd, next, SEEK_SET);
                continue;
            }

            if (!read_exact(h->fd, buf, ck_size)) {
                ESP_LOGE(TAG, "read_frame: short read at frame %lu",
                         (unsigned long)h->current_frame);
                return 0;
            }

            // Seek to exact start of next chunk (padded to 2-byte boundary)
            off_t next = chunk_pos + 8 + ((ck_size + 1u) & ~1u);
            lseek(h->fd, next, SEEK_SET);

            h->current_frame++;
            return ck_size;
        }

        // Non-video chunk — skip it entirely using absolute positioning
        off_t next = chunk_pos + 8 + ((ck_size + 1u) & ~1u);
        lseek(h->fd, next, SEEK_SET);
    }

    ESP_LOGE(TAG, "read_frame: too many non-video chunks");
    return 0;
}

// ── avi_rewind ───────────────────────────────────────────────────────────────

void avi_rewind(avi_handle_t *h)
{
    if (h->fd < 0) return;
    lseek(h->fd, h->movi_offset, SEEK_SET);
    h->current_frame = 0;
    ESP_LOGI(TAG, "Rewound to offset %lu", (unsigned long)h->movi_offset);
}

// ── avi_close ────────────────────────────────────────────────────────────────

void avi_close(avi_handle_t *h)
{
    if (h->fd >= 0) {
        close(h->fd);
        h->fd = -1;
    }
    memset(h, 0, sizeof(*h));
}
