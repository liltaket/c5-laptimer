// Raw flash-backed HTTP endpoints for the offline voice pack and per-pilot
// audio clips on the ESP32-S3 base station (tail 384 KiB of the spiffs
// partition, 0x100000..0x160000; see common/voice_flash.h).
#pragma once

class WebServer;

namespace voiceStore {

bool begin();
void registerHandlers(WebServer& web);

}  // namespace voiceStore
