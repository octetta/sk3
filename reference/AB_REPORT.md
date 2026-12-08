# SK3 Cross-Version A/B Report

- **Refs:** `v5.0.0 HEAD`
- **Generated:** 2026-12-08T14:18:27Z

```text
=== v5.0.0 (401c8c9) ===
AB 01_polyblep_filter_env.sk    | 2.00s | cpu=  4.37ms (457.6x RT) | peak=0.5286 rms=0.1208 | hash=417505778ae30c81
AB 02_fm_bell.sk                | 2.00s | cpu=  7.41ms (269.8x RT) | peak=0.2648 rms=0.0942 | hash=f3a0494ee4c28159
AB 03_cz_phase_dist.sk          | 2.00s | cpu=  4.09ms (488.9x RT) | peak=0.2652 rms=0.1070 | hash=1d1cfb67e7256a5d
AB 04_hard_sync_pitch_env.sk    | 2.00s | cpu=  4.94ms (404.8x RT) | peak=0.2585 rms=0.0901 | hash=795e98ff3bb60a0d
AB 05_noise_ring_filter.sk      | 2.00s | cpu=  4.58ms (437.0x RT) | peak=0.2234 rms=0.0374 | hash=4dc1f398bac4fd8d
AB 06_poly_chord_delay.sk       | 2.50s | cpu= 10.06ms (248.6x RT) | peak=0.8760 rms=0.1562 | hash=6c1249217b8723b5
AB 07_stress_16v.sk             | 2.00s | cpu= 39.20ms ( 51.0x RT) | peak=1.0000 rms=0.4452 | hash=86f65aacd4ae9ab0
AB 08_retrigger_sequence.sk     | 2.00s | cpu=  4.33ms (462.3x RT) | peak=0.5222 rms=0.0750 | hash=7e9a7aeb8811f3ad
AB 09_multistage_env.sk         | 2.00s | cpu=  4.32ms (463.0x RT) | peak=0.3540 rms=0.0983 | hash=f779ddcd1753fd39
AB 10_pwm_am_mod.sk             | 2.00s | cpu=  5.79ms (345.3x RT) | peak=0.4005 rms=0.0806 | hash=ab7ce1469d74995d
AB 11_wavetable_mipmap.sk       | 2.00s | cpu=  3.71ms (538.7x RT) | peak=0.2588 rms=0.0943 | hash=89ea6ec3e7520ed9
AB 12_sh_quant_gliss.sk         | 2.00s | cpu=  4.43ms (451.4x RT) | peak=0.2580 rms=0.1091 | hash=a9eb71bb974e968d
AB 13_sid_lfsr_noise.sk         | 2.00s | cpu=  4.66ms (428.8x RT) | peak=0.2611 rms=0.1190 | hash=3dd11fa4000ec655
AB 14_unison_ladder_drive.sk    | 2.00s | cpu=  7.20ms (278.0x RT) | peak=0.6951 rms=0.2248 | hash=47067de1c88160e0
AB 15_delay_bus_matrix.sk       | 2.50s | cpu=  2.46ms (1016.2x RT) | peak=0.5873 rms=0.0315 | hash=0e1c348f256593c5
AB 16_gen_drum_kit.sk           | 2.00s | cpu=  3.50ms (571.6x RT) | peak=0.3685 rms=0.0834 | hash=c03e2484b9c3b10d
AB patch suite PASSED (16 patches) | peak_rss=73884 KB (72.15 MB)
=== HEAD (6c41cc2, current workspace build) ===
AB 01_polyblep_filter_env.sk    | 2.00s | cpu=  3.50ms (570.9x RT) | peak=0.5286 rms=0.1208 | hash=417505778ae30c81
AB 02_fm_bell.sk                | 2.00s | cpu=  6.52ms (306.5x RT) | peak=0.2648 rms=0.0942 | hash=f3a0494ee4c28159
AB 03_cz_phase_dist.sk          | 2.00s | cpu=  4.11ms (486.2x RT) | peak=0.2652 rms=0.1070 | hash=1d1cfb67e7256a5d
AB 04_hard_sync_pitch_env.sk    | 2.00s | cpu=  5.00ms (400.0x RT) | peak=0.2585 rms=0.0901 | hash=795e98ff3bb60a0d
AB 05_noise_ring_filter.sk      | 2.00s | cpu=  4.40ms (455.0x RT) | peak=0.2234 rms=0.0374 | hash=4dc1f398bac4fd8d
AB 06_poly_chord_delay.sk       | 2.50s | cpu= 11.23ms (222.7x RT) | peak=0.8760 rms=0.1562 | hash=6c1249217b8723b5
AB 07_stress_16v.sk             | 2.00s | cpu= 39.23ms ( 51.0x RT) | peak=1.0000 rms=0.4452 | hash=86f65aacd4ae9ab0
AB 08_retrigger_sequence.sk     | 2.00s | cpu=  5.41ms (369.9x RT) | peak=0.5222 rms=0.0750 | hash=7e9a7aeb8811f3ad
AB 09_multistage_env.sk         | 2.00s | cpu=  4.31ms (463.8x RT) | peak=0.3540 rms=0.0983 | hash=f779ddcd1753fd39
AB 10_pwm_am_mod.sk             | 2.00s | cpu=  5.86ms (341.0x RT) | peak=0.4005 rms=0.0806 | hash=ab7ce1469d74995d
AB 11_wavetable_mipmap.sk       | 2.00s | cpu=  3.72ms (537.5x RT) | peak=0.2588 rms=0.0943 | hash=89ea6ec3e7520ed9
AB 12_sh_quant_gliss.sk         | 2.00s | cpu=  4.39ms (455.6x RT) | peak=0.2580 rms=0.1091 | hash=a9eb71bb974e968d
AB 13_sid_lfsr_noise.sk         | 2.00s | cpu=  4.85ms (412.7x RT) | peak=0.2611 rms=0.1190 | hash=3dd11fa4000ec655
AB 14_unison_ladder_drive.sk    | 2.00s | cpu=  7.28ms (274.6x RT) | peak=0.6951 rms=0.2248 | hash=47067de1c88160e0
AB 15_delay_bus_matrix.sk       | 2.50s | cpu=  2.46ms (1016.8x RT) | peak=0.5873 rms=0.0315 | hash=0e1c348f256593c5
AB 16_gen_drum_kit.sk           | 2.00s | cpu=  3.57ms (559.6x RT) | peak=0.3685 rms=0.0834 | hash=c03e2484b9c3b10d
AB patch suite PASSED (16 patches) | peak_rss=75460 KB (73.69 MB)
=== WAV DIFF: v5.0.0 vs HEAD ===
01_polyblep_filter_env.sk.wav    | BIT-EXACT (env=1.0000 spec=1.0000)
02_fm_bell.sk.wav                | BIT-EXACT (env=1.0000 spec=1.0000)
03_cz_phase_dist.sk.wav          | BIT-EXACT (env=1.0000 spec=1.0000)
04_hard_sync_pitch_env.sk.wav    | BIT-EXACT (env=1.0000 spec=1.0000)
05_noise_ring_filter.sk.wav      | BIT-EXACT (env=1.0000 spec=1.0000)
06_poly_chord_delay.sk.wav       | BIT-EXACT (env=1.0000 spec=1.0000)
07_stress_16v.sk.wav             | BIT-EXACT (env=1.0000 spec=1.0000)
08_retrigger_sequence.sk.wav     | BIT-EXACT (env=1.0000 spec=1.0000)
09_multistage_env.sk.wav         | BIT-EXACT (env=1.0000 spec=1.0000)
10_pwm_am_mod.sk.wav             | BIT-EXACT (env=1.0000 spec=1.0000)
11_wavetable_mipmap.sk.wav       | BIT-EXACT (env=1.0000 spec=1.0000)
12_sh_quant_gliss.sk.wav         | BIT-EXACT (env=1.0000 spec=1.0000)
13_sid_lfsr_noise.sk.wav         | BIT-EXACT (env=1.0000 spec=1.0000)
14_unison_ladder_drive.sk.wav    | BIT-EXACT (env=1.0000 spec=1.0000)
15_delay_bus_matrix.sk.wav       | BIT-EXACT (env=1.0000 spec=1.0000)
16_gen_drum_kit.sk.wav           | BIT-EXACT (env=1.0000 spec=1.0000)
```
