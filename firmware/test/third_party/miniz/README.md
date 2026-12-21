# miniz 3.0.2, decompressor only (PC tests)

`miniz_tinfl.c`, `miniz_tinfl.h` and `miniz_common.h` from
<https://github.com/richgel999/miniz/tree/3.0.2>, unchanged; `miniz.h` and
`miniz_export.h` here are the two lines the build needs. Licence: `LICENSE`
(MIT).

The timer calls the same `tinfl_decompress` from the ESP32-C5's ROM
(ESP-IDF's `esp_rom/include/miniz.h`); the PC tests link this copy instead.
