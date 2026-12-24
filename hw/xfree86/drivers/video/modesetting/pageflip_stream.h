/* SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later */
/*
 * Copyright 2026 Enrico Weigelt <info@metux.net>
 * Physical DRM pageflip stream identity, shared with the Xorg unit tests.
 */
#ifndef _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STREAM_H
#define _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STREAM_H

#include <stdbool.h>
#include <stdint.h>

/* Advance the DRM stream epoch, reserving zero for the uninitialized state. */
static inline uint64_t ms_pageflip_next_stream_id(uint64_t stream_id)
{
    stream_id++;
    if (!stream_id) {
        stream_id++;
    }

    return stream_id;
}

/* Preserve the epoch when another descriptor still owns the same DRM file. */
static inline uint64_t ms_pageflip_stream_id_after_fd_close(
    uint64_t stream_id, bool underlying_stream_alive)
{
    return underlying_stream_alive ? stream_id :
           ms_pageflip_next_stream_id(stream_id);
}

typedef struct ms_pageflip_stream_open_result {
    uint64_t stream_id;
    bool changed;
} ms_pageflip_stream_open_result;

/* Resolve whether a new descriptor refers to a different DRM event stream. */
static inline ms_pageflip_stream_open_result ms_pageflip_stream_after_fd_open(
    uint64_t stream_id, int old_fd, int new_fd)
{
    if (!stream_id) {
        return (struct ms_pageflip_stream_open_result) {
            .stream_id = 1,
        };
    }

    if (old_fd >= 0 && old_fd != new_fd) {
        return (struct ms_pageflip_stream_open_result) {
            .stream_id = ms_pageflip_next_stream_id(stream_id),
            .changed = true,
        };
    }

    return (struct ms_pageflip_stream_open_result) {
        .stream_id = stream_id,
    };
}

/* Match a kernel event to its exact physical stream and sequence. */
static inline bool ms_pageflip_event_matches(uint64_t record_stream,
                                             uint32_t record_seq,
                                             uint64_t stream, uint32_t seq)
{
    return record_stream == stream && record_seq == seq;
}

enum ms_pageflip_physical_result {
    MS_PAGEFLIP_PHYSICAL_MISMATCH,
    MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED,
    MS_PAGEFLIP_PHYSICAL_QUERY_FAILED,
    MS_PAGEFLIP_PHYSICAL_COMPLETED,
};

typedef bool (*ms_pageflip_get_crtc_fb_proc)(void *data, uint32_t crtc_id,
                                             uint32_t *fb_id);

/* Validate an event before querying and committing the observed CRTC FB. */
static inline enum ms_pageflip_physical_result ms_pageflip_physical_complete(
    uint64_t record_stream, uint32_t record_seq, bool accepted,
    uint64_t stream, uint32_t seq, uint32_t crtc_id,
    ms_pageflip_get_crtc_fb_proc get_crtc_fb, void *data,
    uint32_t *current_fb)
{
    if (record_stream != stream || record_seq != seq) {
        return MS_PAGEFLIP_PHYSICAL_MISMATCH;
    }

    if (!accepted) {
        return MS_PAGEFLIP_PHYSICAL_NOT_ACCEPTED;
    }

    if (!get_crtc_fb(data, crtc_id, current_fb)) {
        return MS_PAGEFLIP_PHYSICAL_QUERY_FAILED;
    }

    return MS_PAGEFLIP_PHYSICAL_COMPLETED;
}


/* Keep both sides of a pending pageflip pinned until its physical event. */
static inline bool ms_pageflip_pending_uses_fb(uint64_t record_stream,
                                                uint32_t old_fb_id,
                                                uint32_t target_fb_id,
                                                uint64_t stream,
                                                uint32_t fb_id)
{
    return fb_id && record_stream == stream &&
        (old_fb_id == fb_id || target_fb_id == fb_id);
}

/* Check whether the confirmed CRTC scanout snapshot references an FB. */
static inline bool ms_pageflip_scanout_uses_fb(bool valid,
                                               uint32_t current_fb,
                                               uint32_t fb_id)
{
    return valid && fb_id && current_fb == fb_id;
}

#endif /* _XLIBRE_XSERVER_MODESETTING_PAGEFLIP_STREAM_H */
