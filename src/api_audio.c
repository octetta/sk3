#include "api.h"
#include "synth-state.h"
#include "sk_thread.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "miniaudio.h"
#include "synth.h"
#include "synth-internal.h"
#include "recorder.h"
#include "util.h"

void skred_api_internal_synth_process(float* output, const float* input, int frame_count,
                                      int out_channels, int in_channels, void* userData);
void skred_api_perf_begin(uint32_t sample_rate, uint32_t frame_count, struct timespec *out_start);
void skred_api_perf_end(const struct timespec *start, uint32_t sample_rate,
                        uint32_t frame_count, float *output, uint32_t channels);
int skred_api_engine_started(void);
int skred_api_env_enabled(const char *name);
void skred_api_perf_record_reroute(void);
void skred_api_perf_record_interruption(void);

static void synth_callback(ma_device* pDevice, void* output, const void* input, ma_uint32 frame_count) {
  static int thread_named = 0;
  if (!thread_named) {
    thread_named = 1;
    sk_thread_set_name("sk3:audio");
  }
  struct timespec perf_start;
  skred_api_perf_begin(pDevice && pDevice->sampleRate ? pDevice->sampleRate : (uint32_t)MAIN_SAMPLE_RATE, frame_count, &perf_start);
  static int traced_callback = 0;
  if (!traced_callback && skred_api_env_enabled("SKRED_TRACE_CALLBACK")) {
    traced_callback = 1;
    fprintf(stderr, "# callback: frames=%u playback_channels=%u capture_channels=%u input=%s\n",
            frame_count, pDevice->playback.channels, pDevice->capture.channels,
            input ? "yes" : "no");
  }

  skred_api_internal_synth_process((float*)output, (const float*)input, (int)frame_count, 
                         (int)pDevice->playback.channels, (int)pDevice->capture.channels, 
                         pDevice->pUserData);

#ifdef SKRED_USE_MA_ENGINE
  /* Option 3 test: tick the engine into a scratch buffer so we can measure its overhead without destroying our duplex output. */
  float scratch[8192];
  if (frame_count * pDevice->playback.channels <= 8192) {
      ma_engine_read_pcm_frames(&synth_engine, scratch, frame_count, NULL);
  }
#endif

  recorder_end_block((int)frame_count);
  skred_api_perf_end(&perf_start, pDevice && pDevice->sampleRate ? pDevice->sampleRate : (uint32_t)MAIN_SAMPLE_RATE, frame_count, (float *)output, pDevice->playback.channels);
}

// Audio context and device state
static ma_context synth_context;
static int context_initialized = 0;
static ma_device synth_device;
static int device_initialized = 0;
static int ensure_context_initialized(void) {
    if (!context_initialized) {
        if (ma_context_init(NULL, 0, NULL, &synth_context) == MA_SUCCESS) {
            context_initialized = 1;
        } else {
            return -1;
        }
    }
    return 0;
}

#define SKRED_AUDIO_DEVICE_MAX 64
#define SKRED_AUDIO_NAME_MAX 256
#define SKRED_AUDIO_MESSAGE_MAX 32768
#define SKRED_AUDIO_DEFAULT (-1)
#define SKRED_AUDIO_OFF (-2)

typedef struct {
  ma_device_id id;
  int is_default;
  ma_uint32 native_data_format_count;
  ma_uint32 preferred_channels;
  ma_uint32 preferred_sample_rate;
  char name[SKRED_AUDIO_NAME_MAX];
  char formats[512];
} skred_audio_device_t;

typedef struct {
  int mode;
  ma_device_id id;
  char name[SKRED_AUDIO_NAME_MAX];
} skred_audio_selection_t;

static skred_audio_device_t indev[SKRED_AUDIO_DEVICE_MAX];
static skred_audio_device_t outdev[SKRED_AUDIO_DEVICE_MAX];
static int n_indev = 0;
static int n_outdev = 0;
static skred_audio_selection_t selected_input = {
  .mode = SKRED_AUDIO_OFF,
  .name = "off"
};
static skred_audio_selection_t selected_output = {
  .mode = SKRED_AUDIO_DEFAULT,
  .name = "default"
};
static char active_input[SKRED_AUDIO_NAME_MAX] = "off";
static char active_output[SKRED_AUDIO_NAME_MAX] = "stopped";
static char audio_status[2048];
static char audio_message[SKRED_AUDIO_MESSAGE_MAX];

static void audio_device_notification(const ma_device_notification *notification) {
  if (!notification) return;
  if (notification->type == ma_device_notification_type_rerouted)
    skred_api_perf_record_reroute();
  else if (notification->type == ma_device_notification_type_interruption_began)
    skred_api_perf_record_interruption();
}

static void audio_copy_name(char *dst, size_t dst_size, const char *src) {
  if (!dst || dst_size == 0) return;
  snprintf(dst, dst_size, "%s", src ? src : "");
}

static const char *audio_format_name(ma_format format) {
  switch (format) {
    case ma_format_unknown: return "any";
    case ma_format_u8: return "u8";
    case ma_format_s16: return "s16";
    case ma_format_s24: return "s24";
    case ma_format_s32: return "s32";
    case ma_format_f32: return "f32";
    default: return "?";
  }
}

static void audio_copy_device_info(skred_audio_device_t *dst,
    const ma_device_info *src) {
  if (!dst || !src) return;
  memset(dst, 0, sizeof(*dst));
  dst->id = src->id;
  dst->is_default = src->isDefault ? 1 : 0;
  dst->native_data_format_count = src->nativeDataFormatCount;
  audio_copy_name(dst->name, sizeof(dst->name), src->name);

  size_t used = 0;
  int count = src->nativeDataFormatCount > 64
    ? 64 : (int)src->nativeDataFormatCount;
  for (int i = 0; i < count && used < sizeof(dst->formats); i++) {
    ma_uint32 channels = src->nativeDataFormats[i].channels;
    ma_uint32 rate = src->nativeDataFormats[i].sampleRate;
    const char *format = audio_format_name(src->nativeDataFormats[i].format);
    if (dst->preferred_channels == 0 && channels != 0)
      dst->preferred_channels = channels;
    if (dst->preferred_sample_rate == 0 && rate != 0)
      dst->preferred_sample_rate = rate;

    int written = snprintf(dst->formats + used, sizeof(dst->formats) - used,
      "%s%s/%uch/%uHz",
      used ? " " : "", format, channels, rate);
    if (written < 0) break;
    if ((size_t)written >= sizeof(dst->formats) - used) {
      used = sizeof(dst->formats);
    } else {
      used += (size_t)written;
    }
  }
  if (dst->formats[0] == '\0')
    snprintf(dst->formats, sizeof(dst->formats), "unknown");
}

static void audio_list_device(char *dst, size_t dst_size, size_t *used,
    int index, const skred_audio_device_t *device) {
  if (!dst || !used || !device || *used >= dst_size) return;
  char channels[32];
  char rate[32];
  if (device->preferred_channels)
    snprintf(channels, sizeof(channels), "%u", device->preferred_channels);
  else
    snprintf(channels, sizeof(channels), "unknown");
  if (device->preferred_sample_rate)
    snprintf(rate, sizeof(rate), "%u", device->preferred_sample_rate);
  else
    snprintf(rate, sizeof(rate), "unknown");
  *used += (size_t)snprintf(dst + *used, dst_size - *used,
    "%d%s = %s\n"
    "  channels: %s rate: %s native-formats: %u %s\n",
    index,
    device->is_default ? "*" : "",
    device->name,
    channels,
    rate,
    device->native_data_format_count,
    device->formats);
}

int skred_audio_refresh(void) {
  ma_device_info *playback_infos = NULL;
  ma_device_info *capture_infos = NULL;
  ma_uint32 playback_count = 0;
  ma_uint32 capture_count = 0;
  if (ensure_context_initialized() != 0) return -1;
  if (ma_context_get_devices(&synth_context,
                             &playback_infos, &playback_count,
                             &capture_infos, &capture_count) != MA_SUCCESS) {
    return -1;
  }

  n_outdev = (playback_count > SKRED_AUDIO_DEVICE_MAX)
               ? SKRED_AUDIO_DEVICE_MAX : (int)playback_count;
  for (int i = 0; i < n_outdev; i++) {
    audio_copy_device_info(&outdev[i], &playback_infos[i]);
  }
  n_indev = (capture_count > SKRED_AUDIO_DEVICE_MAX)
              ? SKRED_AUDIO_DEVICE_MAX : (int)capture_count;
  for (int i = 0; i < n_indev; i++) {
    audio_copy_device_info(&indev[i], &capture_infos[i]);
  }
  return 0;
}

int skred_devices(int isCapture) {
  return isCapture ? n_indev : n_outdev;
}

int skred_device_idx(int isCapture, int idx) {
  int count = isCapture ? n_indev : n_outdev;
  return (idx >= 0 && idx < count) ? idx : -1;
}

char *skred_device_str(int isCapture, int idx) {
  int count = isCapture ? n_indev : n_outdev;
  if (idx < 0 || idx >= count) return "";
  return isCapture ? indev[idx].name : outdev[idx].name;
}

int skred_enumerate_devices(int isCapture) {
  if (skred_audio_refresh() != 0) return -1;
  return skred_devices(isCapture);
}

static int audio_init_selected_device(unsigned int sample_rate) {
  ma_device_type type = selected_input.mode == SKRED_AUDIO_OFF
                          ? ma_device_type_playback : ma_device_type_duplex;
  ma_device_config config = ma_device_config_init(type);
  if (selected_output.mode >= 0) {
    config.playback.pDeviceID = &selected_output.id;
  }
  if (selected_input.mode >= 0) {
    config.capture.pDeviceID = &selected_input.id;
  }
  config.playback.format = ma_format_f32;
  config.playback.channels = 0;
  config.capture.format = ma_format_f32;
  config.capture.channels = 0;
  config.sampleRate = sample_rate;
  config.dataCallback = synth_callback;
  config.notificationCallback = audio_device_notification;
  config.periodSizeInFrames = skred_global_engine.requested_frames_per_callback;
  
  /* Disable miniaudio's internal ringbuffer. Skred can handle arbitrary frame counts, 
     so we can eliminate the intermediate buffer and drop latency significantly on all platforms. */
  config.noFixedSizedCallback = MA_TRUE;
  
  /* Force double-buffering (default is often 3) */
  config.periods = 2;
  
  config.performanceProfile = ma_performance_profile_low_latency;
  config.wasapi.usage = ma_wasapi_usage_pro_audio;
  
  /* Disable OS-level software resampling/format conversions which add hidden latency */
  config.alsa.noAutoFormat = MA_TRUE;
  config.alsa.noAutoChannels = MA_TRUE;
  config.alsa.noAutoResample = MA_TRUE;
  config.wasapi.noAutoConvertSRC = MA_TRUE;
  config.wasapi.noDefaultQualitySRC = MA_TRUE;

  config.pUserData = NULL;

  if (ma_device_init(&synth_context, &config, &synth_device) != MA_SUCCESS) {
    return -1;
  }
  device_initialized = 1;

#ifdef SKRED_USE_MA_ENGINE
  ma_engine_config engineConfig = ma_engine_config_init();
  engineConfig.noDevice = MA_TRUE;
  engineConfig.channels = synth_device.playback.channels;
  engineConfig.sampleRate = synth_device.sampleRate;
  if (ma_engine_init(&engineConfig, &synth_engine) != MA_SUCCESS) {
      ma_device_uninit(&synth_device);
      return -1;
  }
  
  ma_data_source_config sourceConfig = ma_data_source_config_init();
  sourceConfig.vtable = &skred_ma_data_source_vtable;
  if (ma_data_source_init(&sourceConfig, &synth_data_source.base) != MA_SUCCESS) {
      ma_engine_uninit(&synth_engine);
      ma_device_uninit(&synth_device);
      return -1;
  }
  // Currently the sound source is just standing by; we will need a ma_sound or node to connect it later
#endif

  ma_device_info info;
  if (ma_device_get_info(&synth_device, ma_device_type_playback, &info) == MA_SUCCESS) {
    audio_copy_name(active_output, sizeof(active_output), info.name);
  } else {
    audio_copy_name(active_output, sizeof(active_output), selected_output.name);
  }
  if (selected_input.mode != SKRED_AUDIO_OFF &&
      ma_device_get_info(&synth_device, ma_device_type_capture, &info) == MA_SUCCESS) {
    audio_copy_name(active_input, sizeof(active_input), info.name);
  } else {
    audio_copy_name(active_input, sizeof(active_input), selected_input.name);
  }
  return 0;
}

static int audio_start_selected_device(void) {
  if (!device_initialized) return -1;
  if (ma_device_start(&synth_device) != MA_SUCCESS) {
    ma_device_uninit(&synth_device);
    device_initialized = 0;
    audio_copy_name(active_output, sizeof(active_output), "stopped");
    audio_copy_name(active_input, sizeof(active_input), "stopped");
    return -1;
  }
  return 0;
}

int skred_audio_disconnect(void) {
  if (device_initialized) {
    ma_device_uninit(&synth_device);
    device_initialized = 0;
  }
  audio_copy_name(active_output, sizeof(active_output), "stopped");
  audio_copy_name(active_input, sizeof(active_input), "stopped");
  return 0;
}

int skred_audio_reconnect(void) {
  if (!skred_api_engine_started()) return 0;
  if (ensure_context_initialized() != 0) return -1;
  skred_audio_disconnect();
  if (audio_init_selected_device((unsigned int)MAIN_SAMPLE_RATE) != 0) return -1;
  return audio_start_selected_device();
}

int skred_audio_select(int is_capture, int selection) {
  skred_audio_device_t *devices = is_capture ? indev : outdev;
  int count = is_capture ? n_indev : n_outdev;
  skred_audio_selection_t *selected =
    is_capture ? &selected_input : &selected_output;
  skred_audio_selection_t previous = *selected;

  if (selection == SKRED_AUDIO_OFF && !is_capture) return -1;
  if (selection < SKRED_AUDIO_OFF || selection >= count) return -1;
  if (selection >= 0) {
    selected->mode = selection;
    selected->id = devices[selection].id;
    audio_copy_name(selected->name, sizeof(selected->name),
                    devices[selection].name);
  } else {
    selected->mode = selection;
    audio_copy_name(selected->name, sizeof(selected->name),
                    selection == SKRED_AUDIO_OFF ? "off" : "default");
  }
  if (skred_audio_reconnect() == 0) return 0;

  *selected = previous;
  skred_audio_reconnect();
  return -1;
}

int skred_audio_running(void) {
  return device_initialized && ma_device_is_started(&synth_device);
}

char *skred_audio_status(void) {
  int running = skred_audio_running();
  unsigned int output_channels = device_initialized ? synth_device.playback.channels : 0;
  unsigned int input_channels =
    (device_initialized && selected_input.mode != SKRED_AUDIO_OFF)
      ? synth_device.capture.channels : 0;
  unsigned int usable_input_channels = input_channels;
  if (usable_input_channels > WAVE_TABLE_CAPTURE_CHANNELS)
    usable_input_channels = WAVE_TABLE_CAPTURE_CHANNELS;
  unsigned int sample_rate = device_initialized
    ? synth_device.sampleRate : (unsigned int)synth_sample_rate_get();
  unsigned int period_frames = device_initialized
    ? synth_device.playback.internalPeriodSizeInFrames : 0;
  unsigned int periods = device_initialized
    ? synth_device.playback.internalPeriods : 0;
  unsigned int buffer_frames = period_frames * periods;
  double buffer_ms = sample_rate
    ? (double)buffer_frames * 1000.0 / (double)sample_rate : 0.0;
  unsigned int output_pairs = output_channels / AUDIO_CHANNELS;
  unsigned int skred_pairs = RECORD_TRACK_COUNT;
  unsigned int stem_pairs = output_pairs > 0 ? output_pairs - 1 : 0;
  if (stem_pairs > RECORD_TRACK_MAX) stem_pairs = RECORD_TRACK_MAX;
  snprintf(audio_status, sizeof(audio_status),
           "audio: %s\n"
           "out: [%s]\n"
           "  requested: [%s]\n"
           "  channels: %u pairs: %u"
           " skred-pairs: %u stem-pairs: %u"
           "\n"
           "in: [%s]\n"
           "  requested: [%s]\n"
           "  channels: %u\n"
           "  capture-waves: w7..w14 usable-channels: %u/%u\n"
           "rate: %u requested-callback-frames: %d\n"
           "device-buffer: period-frames %u periods %u total-frames %u %.3fms\n"
           "%s"
           "%s",
           running ? "running" : "stopped",
           active_output, selected_output.name,
           output_channels, output_pairs
           , skred_pairs, stem_pairs
           , active_input, selected_input.name,
           input_channels, usable_input_channels,
           (unsigned int)WAVE_TABLE_CAPTURE_CHANNELS,
           sample_rate, skred_global_engine.requested_frames_per_callback,
           period_frames, periods, buffer_frames, buffer_ms,
           delay_status(),
           skred_performance_status());
  return audio_status;
}

char *skred_audio_message(void) {
  return audio_message;
}

static int audio_parse_selection(const char *arg, int is_capture, int *selection) {
  char *end = NULL;
  long value;
  if (!arg || arg[0] == '\0') return -1;
  if (strcmp(arg, "default") == 0) {
    *selection = SKRED_AUDIO_DEFAULT;
    return 0;
  }
  if (is_capture && strcmp(arg, "off") == 0) {
    *selection = SKRED_AUDIO_OFF;
    return 0;
  }
  value = strtol(arg, &end, 10);
  if (!end || end == arg || *end != '\0' || value < 0 || value > INT32_MAX) {
    return -1;
  }
  *selection = (int)value;
  return 0;
}

int skred_audio_command(const char *line) {
  char command[16] = {0};
  char argument[64] = {0};
  const char *p = line;
  int selection;
  int fields;
  audio_message[0] = '\0';
  if (!p) return 0;
  while (isspace((unsigned char)*p)) p++;
  fields = sscanf(p, "%15s %63s", command, argument);

  if (strcmp(command, "/als") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /als");
      return -1;
    }
    if (skred_audio_refresh() != 0) {
      snprintf(audio_message, sizeof(audio_message),
               "# audio device refresh failed");
      return -1;
    }
    size_t used = (size_t)snprintf(audio_message, sizeof(audio_message),
                                   "# output devices\n");
    for (int i = 0; i < n_outdev && used < sizeof(audio_message); i++) {
      audio_list_device(audio_message, sizeof(audio_message), &used,
                        i, &outdev[i]);
    }
    if (used < sizeof(audio_message)) {
      used += (size_t)snprintf(audio_message + used,
                               sizeof(audio_message) - used,
                               "# input devices\n");
    }
    for (int i = 0; i < n_indev && used < sizeof(audio_message); i++) {
      audio_list_device(audio_message, sizeof(audio_message), &used,
                        i, &indev[i]);
    }
    return 1;
  }

  if (strcmp(command, "/a?") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /a?");
      return -1;
    }
    snprintf(audio_message, sizeof(audio_message), "# %s",
             skred_audio_status());
    return 1;
  }

  if (strcmp(command, "/png") == 0) {
    if (fields != 1) {
      snprintf(audio_message, sizeof(audio_message), "# usage: /png");
      return -1;
    }
    skred_global_engine.ping_requested = 1;
    snprintf(audio_message, sizeof(audio_message), "# ping queued for next audio callback");
    return 1;
  }

  int is_capture;
  if (strcmp(command, "/aout") == 0) is_capture = 0;
  else if (strcmp(command, "/ain") == 0) is_capture = 1;
  else return 0;

  if (fields != 2 ||
      audio_parse_selection(argument, is_capture, &selection) != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# usage: %s <device|default%s>",
             command, is_capture ? "|off" : "");
    return -1;
  }
  if (selection >= 0 &&
      (is_capture ? n_indev : n_outdev) == 0 &&
      skred_audio_refresh() != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# audio device refresh failed");
    return -1;
  }
  if (skred_audio_select(is_capture, selection) != 0) {
    snprintf(audio_message, sizeof(audio_message),
             "# audio selection failed: %s %s", command, argument);
    return -1;
  }
  snprintf(audio_message, sizeof(audio_message), "# %s",
           skred_audio_status());
  return 1;
}

void skred_set_audio_device(int playback_idx, int capture_idx) {
  if (n_outdev == 0 || n_indev == 0) skred_audio_refresh();
  skred_audio_select(0, playback_idx < 0 ? SKRED_AUDIO_DEFAULT : playback_idx);
  skred_audio_select(1, capture_idx < 0 ? SKRED_AUDIO_OFF : capture_idx);
}


int skred_audio_open_selected(unsigned int *out_sample_rate) {
  if (ensure_context_initialized() != 0) return -1;
  if (audio_init_selected_device(0) != 0) return -1;
  if (out_sample_rate) *out_sample_rate = (unsigned int)synth_device.sampleRate;
  return 0;
}

int skred_audio_start_selected(void) {
  return audio_start_selected_device();
}

void skred_audio_mark_mode(const char *label) {
  audio_copy_name(active_output, sizeof(active_output), label);
  audio_copy_name(active_input, sizeof(active_input), label);
}

void skred_audio_context_shutdown(void) {
  if (context_initialized) {
    ma_context_uninit(&synth_context);
    context_initialized = 0;
  }
}
