# SK3 Render Pipeline Topology

```mermaid
flowchart TD
    subgraph prepass["prepass"]
        voice_active_prepass["voice_active_prepass<br/>opcodes: [v, gate, trig, c, C, F, P, A, XM, PW, sync]"]
    end
    subgraph frame_setup["frame_setup"]
        frame_init["frame_init<br/>opcodes: [rec, rec!]"]
    end
    subgraph voice_dsp["voice_dsp"]
        voice_gate_check["voice_gate_check<br/>opcodes: [v, gate, trig]"]
        voice_glissando["voice_glissando<br/>opcodes: [g, s]"]
        osc_source_select["osc_source_select<br/>opcodes: [w, f, pt, pd, F, FF, fb, cap, metro, tap]"]
        osc_source_capture["osc_source_capture<br/>opcodes: [cap]"]
        osc_source_utility["osc_source_utility<br/>opcodes: [w]"]
        osc_source_noise["osc_source_noise<br/>opcodes: [w, f, pt, pd, F, noise]"]
        osc_source_wavetable_fm["osc_source_wavetable_fm<br/>opcodes: [w, f, pt, pd, F, FF, fb]"]
        voice_loop_check["voice_loop_check<br/>opcodes: [lp, rl]"]
        voice_ring_mod["voice_ring_mod<br/>opcodes: [XM]"]
        voice_sample_hold["voice_sample_hold<br/>opcodes: [h]"]
        voice_noise_mix["voice_noise_mix<br/>opcodes: [nm, ns]"]
        voice_quantize["voice_quantize<br/>opcodes: [bc]"]
        voice_filter["voice_filter<br/>opcodes: [j, k, q, ft, fd]"]
        voice_smoother["voice_smoother<br/>opcodes: [a, s]"]
        voice_amp_env["voice_amp_env<br/>opcodes: [t, te, A]"]
        voice_pause_fade["voice_pause_fade<br/>opcodes: [pause]"]
        voice_latency_probe["voice_latency_probe"]
        voice_scale_output["voice_scale_output"]
        voice_fm_feedback["voice_fm_feedback<br/>opcodes: [fb]"]
        voice_pan["voice_pan<br/>opcodes: [p, P, PP]"]
        voice_sample_tap["voice_sample_tap<br/>opcodes: [rec, rec!]"]
        voice_delay_send_and_sum["voice_delay_send_and_sum<br/>opcodes: [d, D, off]"]
    end
    subgraph mix_effects["mix_effects"]
        master_delay["master_delay<br/>opcodes: [d, D]"]
        master_volume_clip["master_volume_clip<br/>opcodes: [vol, V]"]
    end
    subgraph output_routing["output_routing"]
        master_record_bus["master_record_bus<br/>opcodes: [rec, rec!]"]
    end
    voice_active_prepass -->|"[voice_active, block_active, current_active_voices]"| frame_init
    voice_active_prepass -->|"[voice_active, block_active, current_active_voices]"| voice_gate_check
    voice_gate_check --> voice_glissando
    voice_glissando -->|"[sv.phase_inc[n]]"| osc_source_select
    osc_source_select --> osc_source_capture
    osc_source_select --> osc_source_utility
    osc_source_select --> osc_source_noise
    osc_source_select --> osc_source_wavetable_fm
    osc_source_select -->|"[f, is_capture, sv.sample_r[n]]"| voice_loop_check
    osc_source_select -->|"[f, is_capture, sv.sample_r[n]]"| voice_ring_mod
    voice_ring_mod -->|"[f]"| voice_sample_hold
    voice_sample_hold -->|"[sv.sample[n]]"| voice_noise_mix
    voice_sample_hold -->|"[sv.sample[n]]"| voice_quantize
    voice_quantize -->|"[sv.sample[n]]"| voice_filter
    voice_smoother -->|"[amp]"| voice_amp_env
    voice_filter -->|"[sv.sample[n]]"| voice_amp_env
    voice_amp_env -->|"[final, env, mod]"| voice_pause_fade
    voice_amp_env -->|"[final, env, mod]"| voice_latency_probe
    voice_pause_fade -->|"[final]"| voice_scale_output
    voice_scale_output -->|"[sv.sample[n], sv.sample_r[n]]"| voice_fm_feedback
    voice_scale_output -->|"[sv.sample[n], sv.sample_r[n]]"| voice_pan
    voice_pan -->|"[left, right]"| voice_sample_tap
    voice_pan -->|"[left, right]"| voice_delay_send_and_sum
    voice_delay_send_and_sum -->|"[delay_input_left, delay_input_right, sample_left, sample_right]"| master_delay
    master_delay -->|"[sample_left, sample_right, record_left, record_right]"| master_volume_clip
    master_volume_clip -->|"[sample_left, sample_right]"| master_record_bus
```
