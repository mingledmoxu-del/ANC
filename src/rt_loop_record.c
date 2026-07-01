#define _POSIX_C_SOURCE 200809L

#include <alsa/asoundlib.h>
#include <alloca.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <signal.h>

#define DEFAULT_DEVICE "hw:3,0"
#define DEFAULT_SAMPLE_RATE 16000U
#define DEFAULT_CHANNELS 2U
#define DEFAULT_DURATION_SECONDS 60U
#define DEFAULT_PERIOD_SIZE 256UL
#define DEFAULT_BUFFER_SIZE 1024UL
#define OUTPUT_DIR "runtime_logs"
#define INPUT_RAW OUTPUT_DIR "/input_capture.raw"
#define OUTPUT_RAW OUTPUT_DIR "/output_playback.raw"
#define STATS_CSV OUTPUT_DIR "/runtime_stats.csv"

static volatile sig_atomic_t keep_running = 1;

typedef enum {
    PROCESS_MODE_GAIN = 0,
    PROCESS_MODE_FIR,
    PROCESS_MODE_LMS_STUB,
    PROCESS_MODE_FXLMS_STUB
} ProcessMode;

typedef struct {
    const char *device;
    const char *mode_name;
    unsigned int sample_rate;
    unsigned int channels;
    unsigned int duration_seconds;
    snd_pcm_uframes_t period_size;
    snd_pcm_uframes_t buffer_size;
} RuntimeConfig;

typedef struct {
    ProcessMode mode;
    unsigned int channels;
    int16_t *fir_history;
} ProcessState;

static void signal_handler(int sig) {
    (void)sig;
    keep_running = 0;
}

static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static unsigned int parse_uint_arg(const char *text, unsigned int fallback) {
    char *end = NULL;
    unsigned long value;

    if (text == NULL || *text == '\0') {
        return fallback;
    }

    errno = 0;
    value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value == 0 || value > 0xffffffffUL) {
        return fallback;
    }

    return (unsigned int)value;
}

static ProcessMode parse_process_mode(const char *text, const char **mode_name) {
    if (text == NULL || strcmp(text, "gain") == 0) {
        *mode_name = "gain";
        return PROCESS_MODE_GAIN;
    }
    if (strcmp(text, "fir") == 0) {
        *mode_name = "fir";
        return PROCESS_MODE_FIR;
    }
    if (strcmp(text, "lms_stub") == 0) {
        *mode_name = "lms_stub";
        return PROCESS_MODE_LMS_STUB;
    }
    if (strcmp(text, "fxlms_stub") == 0) {
        *mode_name = "fxlms_stub";
        return PROCESS_MODE_FXLMS_STUB;
    }

    fprintf(stderr, "Unknown mode '%s', fallback to gain\n", text);
    *mode_name = "gain";
    return PROCESS_MODE_GAIN;
}

static int ensure_output_dir(void) {
    if (mkdir(OUTPUT_DIR, 0755) != 0 && errno != EEXIST) {
        fprintf(stderr, "Failed to create %s: %s\n", OUTPUT_DIR, strerror(errno));
        return -1;
    }
    return 0;
}

static int setup_pcm(
    snd_pcm_t *handle,
    snd_pcm_stream_t stream,
    const RuntimeConfig *cfg,
    snd_pcm_uframes_t *actual_period,
    snd_pcm_uframes_t *actual_buffer
) {
    snd_pcm_hw_params_t *hw = NULL;
    snd_pcm_sw_params_t *sw = NULL;
    unsigned int rate = cfg->sample_rate;
    snd_pcm_uframes_t period = cfg->period_size;
    snd_pcm_uframes_t buffer = cfg->buffer_size;
    const char *name = stream == SND_PCM_STREAM_CAPTURE ? "capture" : "playback";
    int err;

    snd_pcm_hw_params_alloca(&hw);

    err = snd_pcm_hw_params_any(handle, hw);
    if (err < 0) {
        fprintf(stderr, "[%s] snd_pcm_hw_params_any failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params_set_access(handle, hw, SND_PCM_ACCESS_RW_INTERLEAVED);
    if (err < 0) {
        fprintf(stderr, "[%s] set access failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params_set_format(handle, hw, SND_PCM_FORMAT_S16_LE);
    if (err < 0) {
        fprintf(stderr, "[%s] set format failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params_set_channels(handle, hw, cfg->channels);
    if (err < 0) {
        fprintf(stderr, "[%s] set channels=%u failed: %s\n", name, cfg->channels, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params_set_rate_near(handle, hw, &rate, NULL);
    if (err < 0) {
        fprintf(stderr, "[%s] set sample_rate=%u failed: %s\n", name, cfg->sample_rate, snd_strerror(err));
        return err;
    }
    if (rate != cfg->sample_rate) {
        fprintf(stderr, "[%s] warning: requested sample_rate=%u, using %u\n", name, cfg->sample_rate, rate);
    }

    err = snd_pcm_hw_params_set_period_size_near(handle, hw, &period, NULL);
    if (err < 0) {
        fprintf(stderr, "[%s] set period_size=%lu failed: %s\n",
                name, (unsigned long)cfg->period_size, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params_set_buffer_size_near(handle, hw, &buffer);
    if (err < 0) {
        fprintf(stderr, "[%s] set buffer_size=%lu failed: %s\n",
                name, (unsigned long)cfg->buffer_size, snd_strerror(err));
        return err;
    }

    err = snd_pcm_hw_params(handle, hw);
    if (err < 0) {
        fprintf(stderr, "[%s] apply hw params failed: %s\n", name, snd_strerror(err));
        return err;
    }

    snd_pcm_hw_params_get_period_size(hw, &period, NULL);
    snd_pcm_hw_params_get_buffer_size(hw, &buffer);
    if (actual_period != NULL) {
        *actual_period = period;
    }
    if (actual_buffer != NULL) {
        *actual_buffer = buffer;
    }

    snd_pcm_sw_params_alloca(&sw);
    err = snd_pcm_sw_params_current(handle, sw);
    if (err < 0) {
        fprintf(stderr, "[%s] get sw params failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_sw_params_set_avail_min(handle, sw, period);
    if (err < 0) {
        fprintf(stderr, "[%s] set avail_min failed: %s\n", name, snd_strerror(err));
        return err;
    }

    if (stream == SND_PCM_STREAM_PLAYBACK) {
        err = snd_pcm_sw_params_set_start_threshold(handle, sw, buffer);
    } else {
        err = snd_pcm_sw_params_set_start_threshold(handle, sw, 1);
    }
    if (err < 0) {
        fprintf(stderr, "[%s] set start_threshold failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_sw_params(handle, sw);
    if (err < 0) {
        fprintf(stderr, "[%s] apply sw params failed: %s\n", name, snd_strerror(err));
        return err;
    }

    err = snd_pcm_prepare(handle);
    if (err < 0) {
        fprintf(stderr, "[%s] prepare failed: %s\n", name, snd_strerror(err));
        return err;
    }

    return 0;
}

static int recover_xrun(snd_pcm_t *handle, const char *name) {
    int err = snd_pcm_prepare(handle);
    if (err < 0) {
        fprintf(stderr, "[%s] XRUN recover failed: %s\n", name, snd_strerror(err));
        return err;
    }
    fprintf(stderr, "[%s] XRUN recovered\n", name);
    return 0;
}

static void retry_delay(void) {
    const struct timespec delay = {0, 1000000L};
    nanosleep(&delay, NULL);
}

static int16_t clamp_int16(int32_t value) {
    if (value > 32767) {
        return 32767;
    }
    if (value < -32768) {
        return -32768;
    }
    return (int16_t)value;
}

static void apply_gain_0_3(const int16_t *input, int16_t *output, size_t sample_count) {
    for (size_t i = 0; i < sample_count; ++i) {
        int32_t scaled = ((int32_t)input[i] * 3) / 10;
        output[i] = clamp_int16(scaled);
    }
}

static int init_process_state(ProcessState *state, ProcessMode mode, unsigned int channels) {
    memset(state, 0, sizeof(*state));
    state->mode = mode;
    state->channels = channels;

    if (mode == PROCESS_MODE_FIR) {
        state->fir_history = calloc((size_t)channels * 3U, sizeof(*state->fir_history));
        if (state->fir_history == NULL) {
            fprintf(stderr, "FIR history allocation failed\n");
            return -ENOMEM;
        }
    }

    return 0;
}

static void free_process_state(ProcessState *state) {
    free(state->fir_history);
    state->fir_history = NULL;
}

static void process_fir_block(ProcessState *state, const int16_t *input, int16_t *output, snd_pcm_sframes_t frames) {
    unsigned int channels = state->channels;

    for (snd_pcm_sframes_t frame = 0; frame < frames; ++frame) {
        for (unsigned int ch = 0; ch < channels; ++ch) {
            size_t sample_index = (size_t)frame * channels + ch;
            size_t hist_index = (size_t)ch * 3U;
            int32_t x0 = input[sample_index];
            int32_t x1 = state->fir_history[hist_index];
            int32_t x2 = state->fir_history[hist_index + 1U];
            int32_t x3 = state->fir_history[hist_index + 2U];
            int32_t y = (x0 + x1 + x2 + x3) / 4;

            output[sample_index] = clamp_int16(y);

            state->fir_history[hist_index + 2U] = state->fir_history[hist_index + 1U];
            state->fir_history[hist_index + 1U] = state->fir_history[hist_index];
            state->fir_history[hist_index] = input[sample_index];
        }
    }
}

static void process_audio_block(
    ProcessState *state,
    const int16_t *input,
    int16_t *output,
    snd_pcm_sframes_t frames
) {
    size_t sample_count = (size_t)frames * state->channels;

    switch (state->mode) {
    case PROCESS_MODE_FIR:
        process_fir_block(state, input, output, frames);
        break;
    case PROCESS_MODE_LMS_STUB:
    case PROCESS_MODE_FXLMS_STUB:
    case PROCESS_MODE_GAIN:
    default:
        apply_gain_0_3(input, output, sample_count);
        break;
    }
}

static int write_frames_basic(
    snd_pcm_t *playback,
    const int16_t *buffer,
    snd_pcm_sframes_t frames,
    unsigned int channels,
    snd_pcm_sframes_t *written_total,
    int *write_error
) {
    snd_pcm_sframes_t written = 0;

    *written_total = 0;
    *write_error = 0;

    while (written < frames && keep_running) {
        snd_pcm_sframes_t rc = snd_pcm_writei(playback, buffer + (written * channels), frames - written);
        if (rc > 0) {
            written += rc;
            *written_total = written;
            continue;
        }
        if (rc == 0) {
            retry_delay();
            continue;
        }
        if (rc == -EINTR) {
            continue;
        }
        if (rc == -EAGAIN) {
            retry_delay();
            continue;
        }
        if (rc == -EPIPE) {
            *write_error = (int)rc;
            return -EPIPE;
        }

        *write_error = (int)rc;
        fprintf(stderr, "[playback] writei failed: %s\n", snd_strerror((int)rc));
        return -1;
    }

    return 0;
}

static int prefill_playback_silence(
    snd_pcm_t *playback,
    snd_pcm_uframes_t period_size,
    snd_pcm_uframes_t buffer_size,
    unsigned int channels,
    long *xrun_count
) {
    int16_t *silence = NULL;
    snd_pcm_uframes_t target_frames = buffer_size;
    snd_pcm_uframes_t filled_frames = 0;
    int err = 0;
    int recoveries = 0;

    if (period_size == 0 || channels == 0) {
        return -EINVAL;
    }
    if (target_frames < period_size) {
        target_frames = period_size;
    }

    silence = calloc((size_t)period_size * channels, sizeof(*silence));
    if (silence == NULL) {
        fprintf(stderr, "[playback] silence buffer allocation failed\n");
        return -ENOMEM;
    }

    while (filled_frames < target_frames && keep_running) {
        snd_pcm_uframes_t remaining = target_frames - filled_frames;
        snd_pcm_sframes_t chunk = (snd_pcm_sframes_t)(remaining < period_size ? remaining : period_size);
        snd_pcm_sframes_t written = 0;
        int write_error = 0;
        int rc = write_frames_basic(playback, silence, chunk, channels, &written, &write_error);

        if (rc == -EPIPE) {
            (*xrun_count)++;
            err = -EPIPE;
            recoveries++;
            if (recover_xrun(playback, "playback") < 0 || recoveries > 8) {
                fprintf(stderr, "[playback] silence prefill failed after XRUN\n");
                break;
            }
            filled_frames = 0;
            continue;
        }
        if (rc < 0) {
            err = write_error;
            break;
        }
        if (written <= 0) {
            retry_delay();
            continue;
        }

        filled_frames += (snd_pcm_uframes_t)written;
    }

    free(silence);

    if (err == -EPIPE && filled_frames >= target_frames) {
        err = 0;
    }
    if (err < 0) {
        return err;
    }

    printf("[playback] prefilled %lu silent frames\n", (unsigned long)filled_frames);
    return 0;
}

static int write_all_frames(
    snd_pcm_t *playback,
    const int16_t *buffer,
    snd_pcm_sframes_t frames,
    unsigned int channels,
    snd_pcm_uframes_t period_size,
    snd_pcm_uframes_t buffer_size,
    long *xrun_count,
    snd_pcm_sframes_t *written_total,
    int *write_error
) {
    snd_pcm_sframes_t written = 0;
    int first_error = 0;
    int consecutive_xruns = 0;

    *written_total = 0;
    *write_error = 0;

    while (written < frames && keep_running) {
        snd_pcm_sframes_t just_written = 0;
        int this_error = 0;
        int rc = write_frames_basic(playback,
                                    buffer + (written * channels),
                                    frames - written,
                                    channels,
                                    &just_written,
                                    &this_error);

        if (just_written > 0) {
            written += just_written;
            *written_total = written;
            consecutive_xruns = 0;
        }

        if (rc == 0) {
            continue;
        }

        if (rc == -EPIPE) {
            int recover_err;
            int prefill_err;
            (*xrun_count)++;
            consecutive_xruns++;
            if (first_error == 0) {
                first_error = -EPIPE;
            }
            recover_err = recover_xrun(playback, "playback");
            if (recover_err < 0) {
                *write_error = recover_err;
                return -1;
            }
            prefill_err = prefill_playback_silence(playback, period_size, buffer_size, channels, xrun_count);
            if (prefill_err < 0) {
                *write_error = prefill_err;
                return -1;
            }
            if (consecutive_xruns > 8) {
                fprintf(stderr, "[playback] too many consecutive XRUNs while writing\n");
                *write_error = -EPIPE;
                return -1;
            }
            continue;
        }

        *write_error = this_error;
        return -1;
    }

    *write_error = first_error;
    return 0;
}

static void log_stats(
    FILE *stats,
    long long timestamp_ms,
    unsigned long loop_index,
    snd_pcm_sframes_t read_frames,
    snd_pcm_sframes_t write_frames,
    int read_error,
    int write_error,
    long xrun_count
) {
    fprintf(stats,
            "%lld,%lu,%ld,%ld,%d,%d,%ld\n",
            timestamp_ms,
            loop_index,
            (long)read_frames,
            (long)write_frames,
            read_error,
            write_error,
            xrun_count);
    fflush(stats);
}

int main(int argc, char **argv) {
    RuntimeConfig cfg;
    snd_pcm_t *capture = NULL;
    snd_pcm_t *playback = NULL;
    snd_pcm_uframes_t actual_capture_period = DEFAULT_PERIOD_SIZE;
    snd_pcm_uframes_t actual_capture_buffer = DEFAULT_BUFFER_SIZE;
    snd_pcm_uframes_t actual_playback_period = DEFAULT_PERIOD_SIZE;
    snd_pcm_uframes_t actual_playback_buffer = DEFAULT_BUFFER_SIZE;
    snd_pcm_uframes_t active_period = DEFAULT_PERIOD_SIZE;
    ProcessState process_state;
    int16_t *input_buffer = NULL;
    int16_t *output_buffer = NULL;
    FILE *input_raw = NULL;
    FILE *output_raw = NULL;
    FILE *stats = NULL;
    long long start_ms;
    uint64_t target_frames;
    uint64_t captured_frames = 0;
    unsigned long loop_index = 0;
    long xrun_count = 0;
    int err;
    int exit_code = 1;
    int fatal_error = 0;

    cfg.device = argc > 1 ? argv[1] : DEFAULT_DEVICE;
    cfg.sample_rate = argc > 2 ? parse_uint_arg(argv[2], DEFAULT_SAMPLE_RATE) : DEFAULT_SAMPLE_RATE;
    cfg.channels = argc > 3 ? parse_uint_arg(argv[3], DEFAULT_CHANNELS) : DEFAULT_CHANNELS;
    cfg.duration_seconds = argc > 4 ? parse_uint_arg(argv[4], DEFAULT_DURATION_SECONDS) : DEFAULT_DURATION_SECONDS;
    cfg.mode_name = "gain";
    process_state.mode = parse_process_mode(argc > 5 ? argv[5] : NULL, &cfg.mode_name);
    cfg.period_size = DEFAULT_PERIOD_SIZE;
    cfg.buffer_size = DEFAULT_BUFFER_SIZE;

    if (cfg.channels == 0 || cfg.channels > 32) {
        fprintf(stderr, "Invalid channels=%u\n", cfg.channels);
        return 1;
    }

    if (init_process_state(&process_state, process_state.mode, cfg.channels) < 0) {
        return 1;
    }

    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    if (ensure_output_dir() != 0) {
        goto cleanup;
    }

    input_raw = fopen(INPUT_RAW, "wb");
    if (input_raw == NULL) {
        fprintf(stderr, "Failed to open %s: %s\n", INPUT_RAW, strerror(errno));
        goto cleanup;
    }

    output_raw = fopen(OUTPUT_RAW, "wb");
    if (output_raw == NULL) {
        fprintf(stderr, "Failed to open %s: %s\n", OUTPUT_RAW, strerror(errno));
        goto cleanup;
    }

    stats = fopen(STATS_CSV, "w");
    if (stats == NULL) {
        fprintf(stderr, "Failed to open %s: %s\n", STATS_CSV, strerror(errno));
        goto cleanup;
    }
    fprintf(stats, "timestamp_ms,loop_index,read_frames,write_frames,read_error,write_error,xrun_count\n");
    fflush(stats);

    err = snd_pcm_open(&capture, cfg.device, SND_PCM_STREAM_CAPTURE, 0);
    if (err < 0) {
        fprintf(stderr, "Failed to open capture device %s: %s\n", cfg.device, snd_strerror(err));
        goto cleanup;
    }

    err = snd_pcm_open(&playback, cfg.device, SND_PCM_STREAM_PLAYBACK, 0);
    if (err < 0) {
        fprintf(stderr, "Failed to open playback device %s: %s\n", cfg.device, snd_strerror(err));
        goto cleanup;
    }

    err = setup_pcm(capture, SND_PCM_STREAM_CAPTURE, &cfg, &actual_capture_period, &actual_capture_buffer);
    if (err < 0) {
        goto cleanup;
    }

    err = setup_pcm(playback, SND_PCM_STREAM_PLAYBACK, &cfg, &actual_playback_period, &actual_playback_buffer);
    if (err < 0) {
        goto cleanup;
    }

    active_period = actual_capture_period < actual_playback_period ? actual_capture_period : actual_playback_period;
    if (active_period == 0) {
        active_period = cfg.period_size;
    }

    input_buffer = calloc((size_t)active_period * cfg.channels, sizeof(*input_buffer));
    output_buffer = calloc((size_t)active_period * cfg.channels, sizeof(*output_buffer));
    if (input_buffer == NULL || output_buffer == NULL) {
        fprintf(stderr, "Audio buffer allocation failed\n");
        goto cleanup;
    }

    printf("device: %s\n", cfg.device);
    printf("sample_rate: %u\n", cfg.sample_rate);
    printf("channels: %u\n", cfg.channels);
    printf("format: SND_PCM_FORMAT_S16_LE\n");
    printf("period_size: %lu\n", (unsigned long)active_period);
    printf("buffer_size: capture=%lu playback=%lu\n",
           (unsigned long)actual_capture_buffer,
           (unsigned long)actual_playback_buffer);
    printf("duration_seconds: %u\n", cfg.duration_seconds);
    printf("mode: %s\n", cfg.mode_name);
    if (process_state.mode == PROCESS_MODE_LMS_STUB) {
        printf("lms_stub is not implemented yet, fallback to gain\n");
    } else if (process_state.mode == PROCESS_MODE_FXLMS_STUB) {
        printf("fxlms_stub is not implemented yet, fallback to gain\n");
    }
    printf("output directory: %s\n", OUTPUT_DIR);
    printf("input raw: %s\n", INPUT_RAW);
    printf("output raw: %s\n", OUTPUT_RAW);
    printf("stats csv: %s\n", STATS_CSV);

    err = prefill_playback_silence(playback,
                                   actual_playback_period,
                                   actual_playback_buffer,
                                   cfg.channels,
                                   &xrun_count);
    if (err < 0) {
        fprintf(stderr, "[playback] initial silence prefill failed: %s\n", snd_strerror(err));
        goto cleanup;
    }

    target_frames = (uint64_t)cfg.sample_rate * cfg.duration_seconds;
    start_ms = monotonic_ms();

    while (keep_running && captured_frames < target_frames) {
        snd_pcm_sframes_t frames_to_read = (snd_pcm_sframes_t)active_period;
        snd_pcm_sframes_t read_frames = 0;
        snd_pcm_sframes_t write_frames = 0;
        int read_error = 0;
        int write_error = 0;
        uint64_t remaining = target_frames - captured_frames;

        if (remaining < (uint64_t)frames_to_read) {
            frames_to_read = (snd_pcm_sframes_t)remaining;
        }

        read_frames = snd_pcm_readi(capture, input_buffer, frames_to_read);
        if (read_frames == -EINTR || read_frames == -EAGAIN) {
            if (read_frames == -EAGAIN) {
                retry_delay();
            }
            continue;
        }
        if (read_frames == -EPIPE) {
            int recover_err;
            read_error = (int)read_frames;
            xrun_count++;
            recover_err = recover_xrun(capture, "capture");
            log_stats(stats, monotonic_ms() - start_ms, loop_index++, 0, 0, read_error, 0, xrun_count);
            if (recover_err < 0) {
                fatal_error = 1;
                break;
            }
            continue;
        }
        if (read_frames < 0) {
            read_error = (int)read_frames;
            fprintf(stderr, "[capture] readi failed: %s\n", snd_strerror((int)read_frames));
            log_stats(stats, monotonic_ms() - start_ms, loop_index++, 0, 0, read_error, 0, xrun_count);
            fatal_error = 1;
            break;
        }
        if (read_frames == 0) {
            log_stats(stats, monotonic_ms() - start_ms, loop_index++, 0, 0, 0, 0, xrun_count);
            continue;
        }

        if (fwrite(input_buffer, sizeof(int16_t) * cfg.channels, (size_t)read_frames, input_raw) != (size_t)read_frames) {
            fprintf(stderr, "Failed to write %s: %s\n", INPUT_RAW, strerror(errno));
            fatal_error = 1;
            break;
        }

        process_audio_block(&process_state, input_buffer, output_buffer, read_frames);

        if (fwrite(output_buffer, sizeof(int16_t) * cfg.channels, (size_t)read_frames, output_raw) != (size_t)read_frames) {
            fprintf(stderr, "Failed to write %s: %s\n", OUTPUT_RAW, strerror(errno));
            fatal_error = 1;
            break;
        }

        if (write_all_frames(playback,
                             output_buffer,
                             read_frames,
                             cfg.channels,
                             actual_playback_period,
                             actual_playback_buffer,
                             &xrun_count,
                             &write_frames,
                             &write_error) != 0) {
            log_stats(stats,
                      monotonic_ms() - start_ms,
                      loop_index++,
                      read_frames,
                      write_frames,
                      0,
                      write_error,
                      xrun_count);
            if (write_error != -EPIPE) {
                fatal_error = 1;
                break;
            }
        } else {
            log_stats(stats,
                      monotonic_ms() - start_ms,
                      loop_index++,
                      read_frames,
                      write_frames,
                      0,
                      write_error,
                      xrun_count);
        }

        captured_frames += (uint64_t)read_frames;
    }

    exit_code = fatal_error ? 1 : 0;

cleanup:
    if (capture != NULL) {
        snd_pcm_drop(capture);
        snd_pcm_close(capture);
    }
    if (playback != NULL) {
        snd_pcm_drop(playback);
        snd_pcm_close(playback);
    }
    if (input_raw != NULL) {
        fclose(input_raw);
    }
    if (output_raw != NULL) {
        fclose(output_raw);
    }
    if (stats != NULL) {
        fclose(stats);
    }
    free_process_state(&process_state);
    free(input_buffer);
    free(output_buffer);

    return exit_code;
}
