# Third-party notices

The menu image (`menu/`, and the file uploaded to M5Burner) contains code from the projects below. Their license texts are in the files named here, or in the component folders that the build downloads (`menu/components/`, `menu/managed_components/`).

## In this repository

| Part | Project | License |
|---|---|---|
| `menu/` | [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo), M5Stack Technology CO LTD | MIT, `menu/LICENSE` |
| `menu/main/apps/app_fluidbox/` | FluidBox, adapted from [V4C38/esp32-fluidbox](https://github.com/V4C38/esp32-fluidbox) | MIT, `menu/main/apps/app_fluidbox/THIRD_PARTY_NOTICES.md` |
| `menu/main/assets/fonts/` | [Commissioner](https://github.com/kosbarts/Commissioner), [Montserrat](https://github.com/JulietaUla/Montserrat) and [Maple Mono](https://github.com/subframe7536/maple-font), as bitmap fonts, and the Montserrat files they are made from | SIL Open Font License 1.1, `menu/main/assets/fonts/OFL.txt` and `menu/main/assets/fonts/montserrat/OFL.txt` |
| parts of `menu/` (`scripts/env_config.py`, `tools/make_icon.py`, the avatar icon) | [n-yokomachi/m5-stopwatch-avatar](https://github.com/n-yokomachi/m5-stopwatch-avatar) | MIT, `LICENSE` |

## Downloaded by the build

| Component | License |
|---|---|
| [ESP-IDF](https://github.com/espressif/esp-idf) 5.5 (with mbedTLS, lwIP, FreeRTOS and the certificate bundle) | Apache-2.0, and the licenses of its own components |
| [mooncake](https://github.com/Forairaaaaa/mooncake), [mooncake_log](https://github.com/Forairaaaaa/mooncake_log) | MIT |
| [M5GFX](https://github.com/m5stack/M5GFX), [M5IOE1](https://github.com/m5stack/M5IOE1), [M5PM1](https://github.com/m5stack/M5PM1) | MIT |
| [MooncakeUI](https://github.com/Forairaaaaa/mooncake-ui), with code from [JPEGDEC](https://github.com/bitbank2/JPEGDEC) | MIT; JPEGDEC Apache-2.0 (`menu/components/mooncake-ui/third_party/`) |
| [ArduinoJson](https://github.com/bblanchon/ArduinoJson) | MIT |
| [BMI270_BMM150_Sensor](https://github.com/lbuque/BMI270_BMM150_Sensor), with the Bosch Sensortec BMI270 and BMM150 APIs | MIT; Bosch APIs BSD-3-Clause |
| [esp-wifi-connect](https://github.com/78/esp-wifi-connect) | MIT |
| [esp_codec_dev](https://components.espressif.com/components/espressif/esp_codec_dev), [i2c_bus](https://components.espressif.com/components/espressif/i2c_bus), [esp-dsp](https://github.com/espressif/esp-dsp), cmake_utilities | Apache-2.0 |

The versions are pinned in `menu/platformio.ini`, `menu/repos.json` and `menu/dependencies.lock`.
