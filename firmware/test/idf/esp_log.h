#pragma once
template <typename... A>
inline void idfLog(const A&...) {}
#define ESP_LOGE(tag, ...) idfLog(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) idfLog(tag, __VA_ARGS__)
