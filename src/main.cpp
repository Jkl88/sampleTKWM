/**
 * Тестовая прошивка TKWifiManager для ESP32-S3.
 * Демонстрирует: begin/loop, кастомные HTTP-маршруты, WebSocket-хук,
 * периодический broadcast, макрос TKWM_FW_VERSION (OTA info), темы из FS.
 */
#define TKWM_USE_LITTLEFS 1
#include <Arduino.h>
#include <TKWifiManager.h>

TKWifiManager wifiMgr(80);

#if defined(LED_BUILTIN)
static const int kLedPin = LED_BUILTIN;
#else
static const int kLedPin = -1;
#endif

static bool     s_ledOn    = false;
static uint32_t s_blinkMs = 0;
static uint32_t s_lastBlinkMs = 0;

static void ledApply() {
    if (kLedPin < 0) return;
    pinMode(kLedPin, OUTPUT);
    digitalWrite(kLedPin, s_ledOn ? HIGH : LOW);
}

// ── Пользовательский WS-хук (всё кроме встроенных "scan" / "status") ────────
// Команды: "ping", "get-info", "led:on", "led:off", "led:blink:<ms>", "bin-demo"
static void myWsHook(uint8_t id, WStype_t type, const uint8_t *payload, size_t len) {
    if (type == WStype_DISCONNECTED) {
        Serial.printf("[WS] клиент %u отключился\n", id);
        return;
    }
    if (type != WStype_TEXT) return;

    String s(reinterpret_cast<const char *>(payload), len);

    if (s == "ping") {
        wifiMgr.ws().sendTXT(id, String("{\"type\":\"pong\",\"t\":") + millis() + "}");
        return;
    }
    if (s == "get-info") {
        String j = "{\"type\":\"info\",\"chip\":\"";
        j += ESP.getChipModel();
        j += "\",\"mode\":\"";
        j += wifiMgr.inCaptive() ? "AP" : "STA";
        j += "\",\"ip\":\"" + wifiMgr.ip().toString() + "\"";
        j += ",\"rssi\":" + String(WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0);
        j += ",\"uptime_ms\":" + String(millis());
        j += ",\"free_heap\":" + String(ESP.getFreeHeap());
        j += "}";
        wifiMgr.ws().sendTXT(id, j);
        return;
    }
    if (s == "led:on") {
        s_blinkMs = 0;
        s_ledOn   = true;
        ledApply();
        return;
    }
    if (s == "led:off") {
        s_blinkMs = 0;
        s_ledOn   = false;
        ledApply();
        return;
    }
    if (s.startsWith("led:blink:")) {
        long p    = s.substring(10).toInt();
        s_blinkMs = (uint32_t)max(p, 50L);
        s_lastBlinkMs = millis();
        return;
    }
    if (s == "bin-demo") {
        uint8_t buf[] = {0x54, 0x4B, 0x57, 0x4D, static_cast<uint8_t>(id)};
        wifiMgr.ws().sendBIN(id, buf, sizeof(buf));
        return;
    }

    wifiMgr.ws().sendTXT(id, "{\"type\":\"error\",\"msg\":\"unknown cmd\"}");
}

static void setupRoutes() {
    wifiMgr.addRoute("/hello", HTTP_GET, []() {
        String s = "TestTKW (TKWifiManager) на ";
        s += ESP.getChipModel();
        s += "\nIP: ";
        s += wifiMgr.ip().toString();
        s += "\nCaptive AP: ";
        s += wifiMgr.inCaptive() ? "yes" : "no";
        wifiMgr.web().send(200, "text/plain; charset=utf-8", s);
    });

    wifiMgr.addRoute("/api/chip", HTTP_GET, []() {
        String json = "{";
        json += "\"chip\":\"" + String(ESP.getChipModel()) + "\"";
        json += ",\"revision\":" + String(ESP.getChipRevision());
        json += ",\"cores\":" + String(ESP.getChipCores());
        json += ",\"flash_mb\":" + String((ESP.getFlashChipSize() + (1 << 19)) >> 20);
        json += ",\"free_heap\":" + String(ESP.getFreeHeap());
        json += "}";
        wifiMgr.web().send(200, "application/json; charset=utf-8", json);
    });

    wifiMgr.addRoute("/api/led", HTTP_POST, []() {
        String cmd = wifiMgr.web().arg("cmd");
        if (kLedPin < 0) {
            wifiMgr.web().send(501, "application/json", "{\"ok\":false,\"msg\":\"no LED\"}");
            return;
        }
        if (cmd == "on") {
            s_blinkMs = 0;
            s_ledOn   = true;
            ledApply();
        } else if (cmd == "off") {
            s_blinkMs = 0;
            s_ledOn   = false;
            ledApply();
        } else if (cmd == "blink") {
            s_blinkMs     = max((uint32_t)wifiMgr.web().arg("ms").toInt(), (uint32_t)50);
            s_lastBlinkMs = millis();
        } else {
            wifiMgr.web().send(400, "application/json", "{\"ok\":false}");
            return;
        }
        wifiMgr.web().send(200, "application/json", "{\"ok\":true}");
    });

    // Пример POST с телом: обёртка над внутренним API переподключения
    wifiMgr.addRoute("/api/reconnect-ui", HTTP_POST, []() {
        wifiMgr.web().send(200, "application/json",
                            "{\"hint\":\"use POST /api/reconnect from built-in API\"}");
    });
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println();
    Serial.println(F("[TestTKW] Старт TKWifiManager (ESP32-S3)"));

    if (kLedPin >= 0) {
        pinMode(kLedPin, OUTPUT);
        digitalWrite(kLedPin, LOW);
    }

    // false — не форматировать LittleFS при каждой загрузке (для теста смените на true один раз)
    wifiMgr.begin(/*apSsidPrefix=*/"TestTKW", /*formatFS=*/false);

    if (!wifiMgr.isFilesystemOk()) {
        Serial.println(F("[TestTKW] FS не смонтирован — веб из PROGMEM, загрузите data/ (uploadfs)"));
    } else {
        Serial.println(F("[TestTKW] LittleFS OK — /index.html, /theme.css из data/ если залиты"));
    }

    setupRoutes();
    wifiMgr.setUserWsHook(myWsHook);

    Serial.println(F("[TestTKW] Готово: /wifi /fs /ota /hello /api/chip WS :81"));
}

static uint32_t s_lastAnnounce = 0;

void loop() {
    wifiMgr.loop();

    if (s_blinkMs && kLedPin >= 0 && millis() - s_lastBlinkMs >= s_blinkMs) {
        s_lastBlinkMs = millis();
        s_ledOn       = !s_ledOn;
        digitalWrite(kLedPin, s_ledOn ? HIGH : LOW);
    }

    if (millis() - s_lastAnnounce > 5000) {
        s_lastAnnounce = millis();
        String j = String("{\"type\":\"heartbeat\",\"mode\":\"");
        j += wifiMgr.inCaptive() ? "AP" : "STA";
        j += "\",\"ip\":\"" + wifiMgr.ip().toString() + "\"";
        j += ",\"heap\":" + String(ESP.getFreeHeap());
        j += "}";
        wifiMgr.ws().broadcastTXT(j);
    }
}
