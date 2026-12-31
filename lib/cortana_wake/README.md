# cortana_wake

Hears "Cortana" on the T-Deck itself. `src/cortana_wake.*` is ours; the rest is copied, unchanged and
trimmed to the files that get linked.

| Part | From | License |
|---|---|---|
| `src/cortana_model.cc` | [Tater Wake Words](https://github.com/TaterTotterson/Tater-Wake-Words) `microWakeWordsV1/cortana.tflite`, as a C array | MIT |
| `src/third_party/tflm` | [esp-tflite-micro](https://github.com/espressif/esp-tflite-micro) v1.3.1, with flatbuffers, gemmlowp and ruy headers | Apache-2.0 |
| `src/third_party/esp_nn` | [esp-nn](https://github.com/espressif/esp-nn) v1.1.0 | Apache-2.0 |
| `src/third_party/microfrontend` | [ESPMicroSpeechFeatures](https://github.com/kahrendt/ESPMicroSpeechFeatures) v1.2.0, with kissfft | Apache-2.0, BSD-3-Clause |

These versions still support Arduino core 2.0.17 (ESP-IDF 4.4). Newer esp-tflite-micro needs ESP-IDF 5.

To use another [microWakeWord](https://github.com/kahrendt/microWakeWord) v2 model, replace the array in
`cortana_model.cc` with the new `.tflite` file's bytes, and copy `probability_cutoff` and
`sliding_window_size` from its `.json` into `cortana_model.h`.
