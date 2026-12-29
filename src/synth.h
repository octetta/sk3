#ifndef SKRED_SYNTH_H
#define SKRED_SYNTH_H

#include "synth-config.h"
#include "synth-state.h"
#include "portable_atomic.h"
#include "sk_error.h"

skred_engine_t *synth_active_get(void);
skred_engine_t *synth_active_bind(skred_engine_t *eng);

#define SAMPLE_COUNT_PUT(n) atomic_store_uint64(&synth_active_get()->sample_count, n)
#define SAMPLE_COUNT_GET() atomic_load_uint64(&synth_active_get()->sample_count)
#define SAMPLE_COUNT_ADD(n) atomic_fetch_add_uint64(&synth_active_get()->sample_count, n)

void synth(skred_engine_t *engine, float *buffer, float *input, int num_frames, int num_channels, void *user);
void synth_capture(skred_engine_t *engine, float *buffer, float *input, int num_frames,
                   int output_channels, int input_channels, void *user);
void synth_init(int vc);
void synth_init_ctx(skred_engine_t *eng, int vc);
void synth_free(void);
void synth_free_ctx(skred_engine_t *eng);

/* Layer 1 event-sink emitters (implemented in skred_dsp.c) */
struct skred_event_sink;
void synth_dsp_global_event_sink_set(const struct skred_event_sink *sink);
void synth_emit_voice_reset(int voice);
void synth_emit_voice_event(uint32_t type, uint64_t sample, int voice);
void synth_emit_cue_event(uint64_t sample, int voice, int wave, int cue_index,
                          uint32_t cue_start, uint32_t cue_end, uint32_t cue_type);

/* Optional Layer 2/4 hooks registered by seq_init / sk_containers_init */
void synth_dsp_tempo_hook_set(float (*get_bpm_fn)(void));
void synth_dsp_container_hooks_set(float (*voice_gain_fn)(int voice),
                                   int (*owner_delay_fn)(int bus),
                                   int (*owner_voice_fn)(int voice));
float synth_host_tempo_bpm(void);
float synth_host_voice_gain(int voice);
int synth_host_owner_delay(int bus);
int synth_host_owner_voice(int voice);

int synth_sample_rate_set(int sample_rate);
int synth_sample_rate_set_ctx(skred_engine_t *eng, int sample_rate);
int synth_sample_rate_get(void);
int synth_sample_rate_get_ctx(const skred_engine_t *eng);
skred_engine_t *synth_active_get(void);
skred_engine_t *synth_active_bind(skred_engine_t *eng);

int wave_quant(int voice, int n);
float quantize_bits_curve(float v, int bits, int curve, uint64_t *rng);

void mmf_init(skred_engine_t *engine, int voice, float freq, float res);
void mmf_set_params(skred_engine_t *engine, int voice, float freq, float res);
int mmf_set_freq(skred_engine_t *engine, int voice, float freq);
int mmf_set_res(skred_engine_t *engine, int voice, float res);
int mmf_set_drive(skred_engine_t *engine, int voice, float drive);
float mmf_process(skred_engine_t *engine, int n, float input);

float cz_phasor(int n, float p, float d, float active_start, float active_end);
int cz_set(int v, int n, float f);
int cmod_set(int voice, int o, float f);
int pulse_width_set(int voice, float pw);
int pwm_mod_set(int voice, int o, float depth);

int envelope_is_flat(int v);
int envelope_set(int voice, float a, float d, float s, float r);
int envelope_multistage_set(int voice, const double *args, int count);
int envelope_velocity(int voice, float f);

void audio_rng_init(uint64_t *rng, uint64_t seed);
uint64_t audio_rng_next(uint64_t *rng);
float audio_rng_float(uint64_t *rng);
float osc_get_phase_inc(skred_engine_t *engine, int v, float f);
void osc_set_freq(skred_engine_t *engine, int v, float f);
float osc_next(skred_engine_t *engine, int voice, float phase_inc);
void osc_set_wave_table_index(skred_engine_t *engine, int voice, int wave);
void osc_trigger(skred_engine_t *engine, int voice);
void osc_hard_sync_sanitize(int voice);
void osc_hard_sync_sanitize_ctx(skred_engine_t *engine, int voice);
int osc_noise_set_type(int voice, int type);
int osc_noise_set_type_ctx(skred_engine_t *engine, int voice, int type);
int osc_noise_set_custom(int voice, int bits, int tap, int dac);
int osc_noise_set_custom_ctx(skred_engine_t *engine, int voice, int bits, int tap, int dac);
void osc_noise_step(int voice);
void osc_noise_step_ctx(skred_engine_t *engine, int voice);
int wave_generate_mipmaps(int w);
int wave_generate_mipmaps_ctx(skred_engine_t *eng, int w);
int wave_generate_mipmaps_ksynth(int w, const double *harmonics, int num_harmonics);
int wave_generate_mipmaps_ksynth_ctx(skred_engine_t *eng, int w, const double *harmonics, int num_harmonics);
int wave_generate_mipmaps_fft(int w);
int wave_generate_mipmaps_fft_ctx(skred_engine_t *eng, int w);
void osc_update_wavetable_mip(int voice);
void osc_update_wavetable_mip_ctx(skred_engine_t *engine, int voice);

int volume_set(float v);
int volume_set_ctx(skred_engine_t *engine, float v);
extern int chorus_bus_active;
extern int reverb_bus_active;
int chorus_bus_set(float rate_hz, float depth_ms, float level, float feedback);
int chorus_bus_set_ctx(skred_engine_t *eng, float rate_hz, float depth_ms, float level, float feedback);
void chorus_bus_get(float *rate_hz, float *depth_ms, float *level, float *feedback);
void chorus_bus_get_ctx(const skred_engine_t *eng, float *rate_hz, float *depth_ms, float *level, float *feedback);
void chorus_bus_process(float in_l, float in_r, float *out_l, float *out_r);
void chorus_bus_process_ctx(skred_engine_t *eng, float in_l, float in_r, float *out_l, float *out_r);
void chorus_bus_clear(void);
void chorus_bus_clear_ctx(skred_engine_t *eng);
int reverb_bus_set(int type, float level, float damp, float room);
int reverb_bus_set_ctx(skred_engine_t *eng, int type, float level, float damp, float room);
void reverb_bus_get(int *type, float *level, float *damp, float *room);
void reverb_bus_get_ctx(const skred_engine_t *eng, int *type, float *level, float *damp, float *room);
void reverb_bus_process(float in_l, float in_r, float *out_l, float *out_r);
void reverb_bus_process_ctx(skred_engine_t *eng, float in_l, float in_r, float *out_l, float *out_r);
void reverb_bus_clear(void);
void reverb_bus_clear_ctx(skred_engine_t *eng);
float volume_get(void);
float volume_get_ctx(const skred_engine_t *engine);
void synth_master_limiter_set(int enabled, float ceiling_db);
void synth_master_limiter_set_ctx(skred_engine_t *eng, int enabled, float ceiling_db);
int synth_master_limiter_enabled(void);
int synth_master_limiter_enabled_ctx(const skred_engine_t *eng);
float synth_master_limiter_ceiling_db(void);
float synth_master_limiter_ceiling_db_ctx(const skred_engine_t *eng);
float synth_master_limiter_gr_db(void);
float synth_master_limiter_gr_db_ctx(const skred_engine_t *eng);

int synth_record_track_set(int voice, int track);
int synth_record_track_set_ctx(skred_engine_t *eng, int voice, int track);
int synth_record_track_get(int voice);
int synth_record_track_get_ctx(const skred_engine_t *eng, int voice);
int synth_track_volume_set(int track, float db);
float synth_track_volume_db_get(int track);
float synth_track_volume_linear_get(int track);
int synth_track_name_set(int track, const char *name);
const char *synth_track_name_get(int track);

int amp_set(int v, float f);
int amp_set_ctx(skred_engine_t *eng, int voice, float f);
int pan_set(int voice, float f);
int pan_set_ctx(skred_engine_t *eng, int voice, float f);
int delay_send_set(skred_engine_t *engine, int voice, float amount);
int delay_params_set(skred_engine_t *engine, int bus, int coarse, int fine, int feedback, int mod_freq,
                     int mod_depth, int level);
void delay_params_get(skred_engine_t *engine, int bus, int *coarse, int *fine, int *feedback, int *mod_freq,
                      int *mod_depth, int *level);
int delay_damping_set(skred_engine_t *engine, int bus, int damping, int hp);
void delay_damping_get(skred_engine_t *engine, int bus, int *damping, int *hp);
int delay_freeze_set(skred_engine_t *engine, int bus, int on);
int delay_freeze_get(skred_engine_t *engine, int bus);
int delay_pingpong_set(skred_engine_t *engine, int bus, int on);
int delay_pingpong_get(skred_engine_t *engine, int bus);
int delay_grit_set(skred_engine_t *engine, int bus, int bits, int native);
void delay_grit_get(skred_engine_t *engine, int bus, int *bits, int *native);
int delay_time_ms_set(skred_engine_t *engine, int bus, float target_ms);
int delay_time_sync_set(skred_engine_t *engine, int bus, float bpm, float division);
void delay_clear(skred_engine_t *engine);
const char *delay_bus_format(int bus);
const char *delay_bus_format_ctx(skred_engine_t *engine, int bus);
const char *delay_format(void);
const char *delay_format_ctx(skred_engine_t *engine);
const char *delay_status(void);
const char *delay_status_ctx(skred_engine_t *engine);

int freq_set(int v, float f);
int freq_set_ctx(skred_engine_t *eng, int voice, float f);
int voice_set(int n, int *old_voice);
int voice_control_events_set(int voice, int enabled);
int voice_control_events_set_ctx(skred_engine_t *eng, int voice, int enabled);
int voice_copy(int v, int n);
int voice_copy_ctx(skred_engine_t *eng, int v, int n);
int wave_set(int voice, int wave);
int wave_set_ctx(skred_engine_t *eng, int voice, int wave);
void osc_reclassify(skred_engine_t *engine, int voice);
int wave_mute(int voice, int state);
int wave_mute_ctx(skred_engine_t *eng, int voice, int state);
int wave_dir(int voice, int state);
int wave_dir_ctx(skred_engine_t *eng, int voice, int state);
int freq_midi(int voice, float note, float cents);
int freq_midi_ctx(skred_engine_t *eng, int voice, float note, float cents);
int freq_bend_set(int voice, float val);
int freq_bend_set_ctx(skred_engine_t *eng, int voice, float val);
int freq_bend_param_set(int voice, float range, float offset);
int freq_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset);
int amp_bend_set(int voice, float val);
int amp_bend_set_ctx(skred_engine_t *eng, int voice, float val);
int amp_bend_param_set(int voice, float range, float offset);
int amp_bend_param_set_ctx(skred_engine_t *eng, int voice, float range, float offset);

int amp_mod_set(int voice, int o, float f, float a);
int amp_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a);
int wave_reset(int voice);
int wave_reset_ctx(skred_engine_t *eng, int voice);
void voice_reset_ctx(skred_engine_t *eng, int i);
void voice_init_ctx(skred_engine_t *eng);
void wave_free_one(int i);
int freq_mod_set(int voice, int o, float f, float a);
int freq_mod_mode_set(int voice, int mode);
int freq_feedback_set(int voice, float amount);
int freq_ratio_set(int voice, float ratio, float offset_hz);

char *voice_format(int v, char *out, size_t out_size, int verbose);
char *voice_format_ctx(const struct skred_engine_s *eng, int v, char *out, size_t out_size, int verbose);
char *voice_format_long(int v, char *out, size_t out_size);
char *voice_format_long_ctx(const struct skred_engine_s *eng, int v, char *out, size_t out_size);
struct skred_engine_s;
char *voice_format_gen_ctx(const struct skred_engine_s *eng, int v, char *out, size_t out_size, int verbose);
int voice_is_configured_gen_ctx(const struct skred_engine_s *eng, int v);
int voice_graph_edges_gen_ctx(const struct skred_engine_s *eng, int voice, int *out_to, int *out_type, const char **out_name, int max_edges);
void wave_reset_gen_ctx(struct skred_engine_s *eng, int v);
void voice_copy_gen_ctx(struct skred_engine_s *eng, int dst, int src);
char *voice_format_gen(int v, char *out, size_t out_size, int verbose);
int voice_is_configured_gen(int v);
int voice_graph_edges_gen(int voice, int *out_to, int *out_type, const char **out_name, int max_edges);
void wave_reset_gen(int v);
void voice_copy_gen(int dst, int src);
int voice_trigger(int voice);
int voice_trigger_ctx(skred_engine_t *eng, int voice);
int wave_default(int voice);
int wave_default_ctx(skred_engine_t *eng, int voice);
int wave_loop(int voice, int state);
int wave_loop_ctx(skred_engine_t *eng, int voice, int state);
int wave_loop_count(int voice, int count);
int wave_loop_count_ctx(skred_engine_t *eng, int voice, int count);
int wave_loop_points_set(int wave, int start, int end);
int wave_loop_points_set_ctx(skred_engine_t *engine, int wave, int start, int end);
int voice_wave_range_set(int voice, int start, int end);
int voice_wave_range_set_ctx(skred_engine_t *engine, int voice, int start, int end);
int voice_wave_range_reset(int voice);
int voice_wave_range_reset_ctx(skred_engine_t *engine, int voice);
int voice_loop_points_set(int voice, int start, int end);
int voice_loop_points_set_ctx(skred_engine_t *engine, int voice, int start, int end);
int voice_loop_points_reset(int voice);
int voice_loop_points_reset_ctx(skred_engine_t *engine, int voice);
int voice_channel_pair_set(int voice, int pair);
int voice_channel_pair_set_ctx(skred_engine_t *eng, int voice, int pair);
int voice_channel_pair_get(int voice);
int voice_jump_to_cue(int voice, int cue_idx);
int voice_jump_to_cue_ctx(skred_engine_t *eng, int voice, int cue_idx);
int voice_jump_to_cue_label(int voice, const char *label);
int voice_jump_to_cue_label_ctx(skred_engine_t *eng, int voice, const char *label);
int cz_set_ctx(skred_engine_t *eng, int v, int n, float f);
int cmod_set_ctx(skred_engine_t *eng, int voice, int o, float f);
int pulse_width_set_ctx(skred_engine_t *eng, int voice, float pw);
int pwm_mod_set_ctx(skred_engine_t *eng, int voice, int o, float depth);
int wave_quant_ctx(skred_engine_t *eng, int voice, int n);
int freq_mod_set_ctx(skred_engine_t *eng, int voice, int o, float f, float a);
int freq_mod_mode_set_ctx(skred_engine_t *eng, int voice, int mode);
int freq_feedback_set_ctx(skred_engine_t *eng, int voice, float amount);
int freq_ratio_set_ctx(skred_engine_t *eng, int voice, float ratio, float offset_hz);
int envelope_set_ctx(skred_engine_t *eng, int voice, float a, float d, float s, float r);
int envelope_velocity_ctx(skred_engine_t *eng, int voice, float f);
int wave_cue_add(int wave_slot, uint32_t start, uint32_t end, const char *label, int type);
int wave_cue_add_ctx(skred_engine_t *eng, int wave_slot, uint32_t start, uint32_t end, const char *label, int type);
int wave_cue_clear(int wave_slot);
int wave_cue_clear_ctx(skred_engine_t *eng, int wave_slot);
double midi2hz(float midi_note, double cents);

void wave_table_init(int flag);
void wave_table_init_ctx(skred_engine_t *eng, int flag);
void wave_free(void);
void wave_free_ctx(skred_engine_t *eng);
void wave_free_one(int i);
void wave_free_one_ctx(skred_engine_t *eng, int i);
void voice_init(void);
void synth_grain_voice_reset(int voice);
void synth_grain_voice_reset_ctx(skred_engine_t *eng, int voice);
void synth_grain_voice_seek(int voice, double pos);
void synth_grain_voice_seek_ctx(skred_engine_t *eng, int voice, double pos);
float synth_grain_process_sample(int voice, const float *src, size_t src_len);
float synth_grain_process_sample_ctx(skred_engine_t *eng, int voice, const float *src, size_t src_len);
float synth_grain_process_live(int voice, int ch);
float synth_grain_process_live_ctx(skred_engine_t *eng, int voice, int ch);

char *synth_stats(void);
void synth_voice_bench(int voice);
void normalize_preserve_zero(float *data, int length);

/* Canonical synth_voice_* function aliases for consistency */
#define synth_voice_set_freq freq_set
#define synth_voice_set_amp amp_set
#define synth_voice_set_pan pan_set
#define synth_voice_set_wave wave_set
#define synth_voice_reset wave_reset
#define synth_voice_trigger voice_trigger
#define synth_voice_copy voice_copy
#define synth_voice_set_loop wave_loop
#define synth_voice_set_direction wave_dir
#define synth_voice_set_mute wave_mute

/* Canonical synth_filter_* function aliases */
#define synth_filter_init mmf_init
#define synth_filter_set_params mmf_set_params
#define synth_filter_set_freq mmf_set_freq
#define synth_filter_set_res mmf_set_res
#define synth_filter_set_drive mmf_set_drive
#define synth_filter_process mmf_process

/* Canonical synth_envelope_* function aliases */
#define synth_envelope_set envelope_set

#endif /* SKRED_SYNTH_H */
