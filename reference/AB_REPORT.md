# SK3 Cross-Version A/B Report

- **Refs:** `v3.1.0 v4.2.10 HEAD`
- **Generated:** 2026-12-08T08:56:35Z

```text
=== v3.1.0 (68354d2) ===
AB 01_polyblep_filter_env.sk    | 2.00s | cpu=  3.82ms (524.2x RT) | peak=0.5286 rms=0.1208 | hash=f5cedf5d27b887b1
AB 02_fm_bell.sk                | 2.00s | cpu=  7.30ms (273.9x RT) | peak=0.2648 rms=0.0943 | hash=b4aa8f5be90031d1
AB 03_cz_phase_dist.sk          | 2.00s | cpu=  4.52ms (442.6x RT) | peak=0.2653 rms=0.1070 | hash=fe69a344f8f85c45
AB 04_hard_sync_pitch_env.sk    | 2.00s | cpu=  5.64ms (354.7x RT) | peak=0.2585 rms=0.0901 | hash=6f82acffa6ff91b5
AB 05_noise_ring_filter.sk      | 2.00s | cpu=  6.00ms (333.1x RT) | peak=0.2479 rms=0.0370 | hash=60c5158ff7391219
AB 06_poly_chord_delay.sk       | 2.50s | cpu= 11.13ms (224.7x RT) | peak=0.8893 rms=0.1560 | hash=f3b169da9189df11
AB 07_stress_16v.sk             | 2.00s | cpu= 47.24ms ( 42.3x RT) | peak=1.0000 rms=0.4403 | hash=731ff35191c19098
AB 08_retrigger_sequence.sk     | 2.00s | cpu=  4.74ms (421.6x RT) | peak=0.5190 rms=0.0750 | hash=6543c69b999fb2d1
AB 09_multistage_env.sk         | 2.00s | cpu=  5.12ms (390.4x RT) | peak=0.3640 rms=0.0983 | hash=6847bd130ae455f1
AB 10_pwm_am_mod.sk             | 2.00s | cpu=  8.48ms (235.7x RT) | peak=0.4215 rms=0.0858 | hash=795e0b69bdabf001
AB 11_wavetable_mipmap.sk       | 2.00s | cpu=  4.00ms (500.0x RT) | peak=0.2622 rms=0.0945 | hash=4a7615058c98912d
AB 12_sh_quant_gliss.sk         | 2.00s | cpu=  4.66ms (428.8x RT) | peak=0.2567 rms=0.1088 | hash=11d9f758ac6806f1
AB 13_sid_lfsr_noise.sk         | 2.00s | cpu=  5.24ms (381.9x RT) | peak=0.2626 rms=0.1195 | hash=122bf8f64bcdb265
AB 14_unison_ladder_drive.sk    | 2.00s | cpu=  8.77ms (228.0x RT) | peak=0.6867 rms=0.2019 | hash=aefe45fd10806559
AB 15_delay_bus_matrix.sk       | 2.50s | cpu=  2.70ms (926.1x RT) | peak=0.5922 rms=0.0311 | hash=cb09571f4c50bd4d
AB 16_gen_drum_kit.sk           | 2.00s | cpu=  4.22ms (473.5x RT) | peak=0.2656 rms=0.0834 | hash=6a9393f5008fa3b5
AB patch suite PASSED (16 patches) | peak_rss=72188 KB (70.50 MB)
=== v4.2.10 (f51af1a) ===
AB 01_polyblep_filter_env.sk    | 2.00s | cpu=  4.41ms (453.3x RT) | peak=0.5286 rms=0.1208 | hash=f5cedf5d27b887b1
AB 02_fm_bell.sk                | 2.00s | cpu=  7.64ms (261.8x RT) | peak=0.2648 rms=0.0943 | hash=b4aa8f5be90031d1
AB 03_cz_phase_dist.sk          | 2.00s | cpu=  5.10ms (392.4x RT) | peak=0.2653 rms=0.1070 | hash=fe69a344f8f85c45
AB 04_hard_sync_pitch_env.sk    | 2.00s | cpu=  6.05ms (330.5x RT) | peak=0.2590 rms=0.0901 | hash=2ef7055d673a2b75
AB 05_noise_ring_filter.sk      | 2.00s | cpu=  5.99ms (333.9x RT) | peak=0.2363 rms=0.0371 | hash=df1090db0abbc365
AB 06_poly_chord_delay.sk       | 2.50s | cpu= 11.77ms (212.4x RT) | peak=0.9022 rms=0.1566 | hash=ae716771ad983046
AB 07_stress_16v.sk             | 2.00s | cpu= 45.15ms ( 44.3x RT) | peak=1.0000 rms=0.4407 | hash=317d3f3552398e2f
AB 08_retrigger_sequence.sk     | 2.00s | cpu=  5.03ms (397.4x RT) | peak=0.5212 rms=0.0750 | hash=1487ec7650085361
AB 09_multistage_env.sk         | 2.00s | cpu=  5.42ms (368.8x RT) | peak=0.3502 rms=0.0983 | hash=e6169fb19d905dbd
AB 10_pwm_am_mod.sk             | 2.00s | cpu=  8.10ms (246.9x RT) | peak=0.3883 rms=0.0816 | hash=fbc1357f7000d569
AB 11_wavetable_mipmap.sk       | 2.00s | cpu=  4.52ms (442.3x RT) | peak=0.2621 rms=0.0945 | hash=bad06a005ebbf7a1
AB 12_sh_quant_gliss.sk         | 2.00s | cpu=  5.30ms (377.2x RT) | peak=0.2445 rms=0.1089 | hash=ccd5d7d0f1296909
AB 13_sid_lfsr_noise.sk         | 2.00s | cpu=  5.53ms (361.5x RT) | peak=0.2626 rms=0.1195 | hash=b87e9aeaf1b1dff9
AB 14_unison_ladder_drive.sk    | 2.00s | cpu=  9.09ms (220.0x RT) | peak=0.6972 rms=0.2140 | hash=4fc56eacff7c6355
AB 15_delay_bus_matrix.sk       | 2.50s | cpu=  2.64ms (946.3x RT) | peak=0.5922 rms=0.0311 | hash=c05ecef93a54b3bd
AB 16_gen_drum_kit.sk           | 2.00s | cpu=  4.70ms (425.2x RT) | peak=0.2656 rms=0.0834 | hash=6a9393f5008fa3b5
AB patch suite PASSED (16 patches) | peak_rss=73212 KB (71.50 MB)
=== HEAD (8e8fa77, current workspace build) ===
AB 01_polyblep_filter_env.sk    | 2.00s | cpu=  4.41ms (453.6x RT) | peak=0.5286 rms=0.1208 | hash=417505778ae30c81
AB 02_fm_bell.sk                | 2.00s | cpu=  7.75ms (258.2x RT) | peak=0.2648 rms=0.0942 | hash=f3a0494ee4c28159
AB 03_cz_phase_dist.sk          | 2.00s | cpu=  4.98ms (401.6x RT) | peak=0.2652 rms=0.1070 | hash=1d1cfb67e7256a5d
AB 04_hard_sync_pitch_env.sk    | 2.00s | cpu=  5.99ms (334.1x RT) | peak=0.2585 rms=0.0901 | hash=795e98ff3bb60a0d
AB 05_noise_ring_filter.sk      | 2.00s | cpu=  5.25ms (381.2x RT) | peak=0.2234 rms=0.0374 | hash=4dc1f398bac4fd8d
AB 06_poly_chord_delay.sk       | 2.50s | cpu= 11.69ms (213.9x RT) | peak=0.8760 rms=0.1562 | hash=6c1249217b8723b5
AB 07_stress_16v.sk             | 2.00s | cpu= 46.31ms ( 43.2x RT) | peak=1.0000 rms=0.4452 | hash=86f65aacd4ae9ab0
AB 08_retrigger_sequence.sk     | 2.00s | cpu=  5.12ms (390.7x RT) | peak=0.5222 rms=0.0750 | hash=7e9a7aeb8811f3ad
AB 09_multistage_env.sk         | 2.00s | cpu=  5.12ms (390.6x RT) | peak=0.3540 rms=0.0983 | hash=f779ddcd1753fd39
AB 10_pwm_am_mod.sk             | 2.00s | cpu=  6.95ms (287.8x RT) | peak=0.4005 rms=0.0806 | hash=ab7ce1469d74995d
AB 11_wavetable_mipmap.sk       | 2.00s | cpu=  4.35ms (459.7x RT) | peak=0.2588 rms=0.0943 | hash=89ea6ec3e7520ed9
AB 12_sh_quant_gliss.sk         | 2.00s | cpu=  9.07ms (220.6x RT) | peak=0.2580 rms=0.1091 | hash=a9eb71bb974e968d
AB 13_sid_lfsr_noise.sk         | 2.00s | cpu=  5.90ms (338.9x RT) | peak=0.2611 rms=0.1190 | hash=3dd11fa4000ec655
AB 14_unison_ladder_drive.sk    | 2.00s | cpu=  8.70ms (229.9x RT) | peak=0.6951 rms=0.2248 | hash=47067de1c88160e0
AB 15_delay_bus_matrix.sk       | 2.50s | cpu=  2.93ms (853.5x RT) | peak=0.5873 rms=0.0315 | hash=0e1c348f256593c5
AB 16_gen_drum_kit.sk           | 2.00s | cpu=  4.69ms (426.3x RT) | peak=0.3685 rms=0.0834 | hash=c03e2484b9c3b10d
AB patch suite PASSED (16 patches) | peak_rss=73508 KB (71.79 MB)
=== WAV DIFF: v3.1.0 vs v4.2.10 ===
01_polyblep_filter_env.sk.wav    | BIT-EXACT (env=1.0000 spec=1.0000)
02_fm_bell.sk.wav                | BIT-EXACT (env=1.0000 spec=1.0000)
03_cz_phase_dist.sk.wav          | BIT-EXACT (env=1.0000 spec=1.0000)
04_hard_sync_pitch_env.sk.wav    | max_diff=0.4972 SNR=  2.4dB | env=1.0000 spec=0.9977
05_noise_ring_filter.sk.wav      | max_diff=0.0953 SNR=  9.4dB | env=0.9966 spec=0.9697
06_poly_chord_delay.sk.wav       | max_diff=0.5626 SNR=  2.3dB | env=0.9933 spec=0.8810
07_stress_16v.sk.wav             | max_diff=1.0692 SNR=  9.0dB | env=0.9993 spec=0.9795
08_retrigger_sequence.sk.wav     | max_diff=0.5317 SNR=  6.6dB | env=1.0000 spec=0.9990
09_multistage_env.sk.wav         | max_diff=0.4507 SNR= 14.0dB | env=0.9999 spec=0.9955
10_pwm_am_mod.sk.wav             | max_diff=0.6470 SNR= -0.2dB | env=0.8654 spec=0.9343
11_wavetable_mipmap.sk.wav       | max_diff=0.5009 SNR=  6.0dB | env=0.9996 spec=0.9886
12_sh_quant_gliss.sk.wav         | max_diff=0.4225 SNR=  5.7dB | env=0.9994 spec=0.9971
13_sid_lfsr_noise.sk.wav         | max_diff=0.3089 SNR= 13.5dB | env=1.0000 spec=0.9984
14_unison_ladder_drive.sk.wav    | max_diff=0.9642 SNR= -1.4dB | env=0.9674 spec=0.8194
15_delay_bus_matrix.sk.wav       | max_diff=0.5670 SNR=  8.3dB | env=1.0000 spec=1.0000
16_gen_drum_kit.sk.wav           | BIT-EXACT (env=1.0000 spec=1.0000)
=== WAV DIFF: v4.2.10 vs HEAD ===
01_polyblep_filter_env.sk.wav    | max_diff=0.0000 SNR=108.8dB | env=1.0000 spec=1.0000
02_fm_bell.sk.wav                | max_diff=0.0144 SNR= 30.1dB | env=0.9995 spec=1.0000
03_cz_phase_dist.sk.wav          | max_diff=0.5146 SNR= -4.5dB | env=0.9968 spec=0.8264
04_hard_sync_pitch_env.sk.wav    | max_diff=0.4972 SNR=  2.4dB | env=1.0000 spec=0.9977
05_noise_ring_filter.sk.wav      | max_diff=0.3580 SNR= -2.9dB | env=0.9838 spec=0.9447
06_poly_chord_delay.sk.wav       | max_diff=1.0837 SNR= -1.0dB | env=0.9942 spec=0.8620
07_stress_16v.sk.wav             | max_diff=1.5645 SNR=  6.3dB | env=0.9992 spec=0.9689
08_retrigger_sequence.sk.wav     | max_diff=0.5910 SNR= -4.3dB | env=0.9945 spec=0.9123
09_multistage_env.sk.wav         | max_diff=0.6060 SNR= -4.2dB | env=0.9968 spec=0.7803
10_pwm_am_mod.sk.wav             | max_diff=0.5692 SNR= -4.1dB | env=0.8306 spec=0.7490
11_wavetable_mipmap.sk.wav       | max_diff=0.3069 SNR= -4.7dB | env=0.9321 spec=0.8761
12_sh_quant_gliss.sk.wav         | max_diff=0.3093 SNR= -4.7dB | env=0.9864 spec=0.8270
13_sid_lfsr_noise.sk.wav         | max_diff=0.4895 SNR= -0.7dB | env=0.9991 spec=0.9030
14_unison_ladder_drive.sk.wav    | max_diff=1.3253 SNR= -4.6dB | env=0.9864 spec=0.8052
15_delay_bus_matrix.sk.wav       | max_diff=0.8403 SNR= -4.3dB | env=0.9976 spec=0.9725
16_gen_drum_kit.sk.wav           | max_diff=0.4937 SNR= 34.4dB | env=1.0000 spec=1.0000
```
