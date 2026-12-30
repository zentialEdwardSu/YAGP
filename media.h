#pragma once
#ifdef __cplusplus
extern "C" {
#endif
enum { MEDIA_PLAYBACK = 1, MEDIA_PEAK = 2 };
typedef enum PlaybackState { MEDIA_UNAVAILABLE, MEDIA_NONE, MEDIA_STOPPED, MEDIA_PAUSED, MEDIA_PLAYING } PlaybackState;
typedef struct MediaSample {
    PlaybackState state;
    float peak; /* -1 = unavailable */
    unsigned peak_serial;
} MediaSample;
void media_request(unsigned flags, void *wakeup);
MediaSample media_snapshot(void);
void media_shutdown(void);
#ifdef __cplusplus
}
#endif
