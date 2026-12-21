#ifdef HOST
#include "HostArduino.h"   // sustituto mínimo de Arduino.h (sin Arduino-Emulator)
#else
#include <Arduino.h>
#endif
#include <string.h>
#include <string>
#include "config.h"
#include "App.h"
#include "PMI80Core.h"
#include "TapeStore.h"

#ifndef HOST
  // ================= Lógica para ESP32 y ESP8266 =================
  #if defined(ESP8266)
    #include <ESP8266WiFi.h>
    #include <ESP8266mDNS.h>
  #else
    #include <WiFi.h>
    #include <ESPmDNS.h>
  #endif
  #include <LittleFS.h>
  #include <ESPAsyncWebServer.h>
  #include <ArduinoJson.h>
  // Modo STA (-DPMI80_WIFI_STA, entorno esp32dev_sta): se conecta al SSID de include/secrets.h.
  // Sin esa opción el ESP32 crea su propio punto de acceso (AP).
  #ifdef PMI80_WIFI_STA
    #include "secrets.h"   // WIFI_SSID / WIFI_PASSWORD (copiar de secrets_example.h)
  #endif

  // Se mantiene el servidor asíncrono porque la interfaz usa WebSocket.
  static AsyncWebServer server(80);
  static AsyncWebSocket ws("/ws");

  // El display se reenvía aunque no cambie; la interfaz web cierra un socket
  // que permanece mudo 12 s, así que esto debe quedar muy por debajo.
  static constexpr uint32_t DISPLAY_HEARTBEAT_MS = 3000;
  static uint32_t lastDisplayMs = 0;
  static uint32_t lastSendMs = 0;
  static uint32_t lastCleanupMs = 0;
  static bool hadClients = false;

  struct HexUploadContext {          // cuerpo de una subida (HEX o bloque de casete)
    std::string content;
    bool tooLarge = false;
  };

  static int tapeNumber(AsyncWebServerRequest* request) {
    return request->hasParam("n") ? request->getParam("n")->value().toInt() : -1;
  }

  #ifdef PMI80_WIFI_STA
  static uint32_t lastWiFiRetryMs = 0;
  static bool mdnsStarted = false;
  #if !defined(ESP8266)   // en ESP8266 el estado se consulta desde loop(), sin eventos
  static volatile bool mdnsPending = false;

  static void onWiFiEvent(WiFiEvent_t event, WiFiEventInfo_t info) {
    (void)info;
    switch (event) {
      case ARDUINO_EVENT_WIFI_STA_GOT_IP:
        Serial.print("[PMI80] Wi-Fi connected; IP: ");
        Serial.println(WiFi.localIP());
        mdnsPending = true;  // se arranca desde loop(), no desde la tarea de eventos
        break;
      case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
        Serial.println("[PMI80] Wi-Fi disconnected; retrying...");
        break;
      default:
        break;
    }
  }
  #endif  // !ESP8266
  #endif  // PMI80_WIFI_STA

  static void sendDisplay(AsyncWebSocketClient* client) {
    char json[app::DISPLAY_JSON_MAX];
    int n = app::displayJson(json, sizeof(json));
    if (n > 0 && client && client->status() == WS_CONNECTED && client->canSend())
      client->text(json, n);
  }

  static void onWsEvent(AsyncWebSocket* srv, AsyncWebSocketClient* client,
                        AwsEventType type, void* arg, uint8_t* data, size_t len) {
    (void)srv; (void)arg;
    if (type == WS_EVT_CONNECT) {
      sendDisplay(client);
      return;
    }
    if (type != WS_EVT_DATA || data == nullptr || len == 0) return;

    JsonDocument doc;
    if (deserializeJson(doc, data, len)) return;
    // Entradas del 8255 n.º 2 (sin panel en la web, pero el protocolo las admite): {"in":"a","v":255}
    const char* in = doc["in"] | "";
    if (in[0]) { pmi80::setInput(in[0], (uint8_t)(doc["v"] | 255)); return; }
    const char* key = doc["key"] | "";
    const bool pressed = doc["pressed"] | false;
    if (!key[0]) return;

    // El teclado es una matriz leída por la ROM: se transmiten pulsación y suelta.
    // RE detiene la CPU mientras está pulsada y arranca desde 0000h al soltarla.
    if (!pmi80::setKey(key, pressed)) Serial.printf("[PMI80] unknown key '%s'\n", key);
  }

  #if !defined(ESP8266)
  // La CPU 8080 corre en su propia tarea del core 1. Wi-Fi y AsyncTCP viven en
  // el core 0 (CONFIG_ASYNC_TCP_RUNNING_CORE en platformio.ini).
  // El ESP8266 solo tiene un núcleo: allí pump() se llama desde loop().
  static void emuTask(void*) {
    for (;;) {
      app::pump(micros());
      vTaskDelay(1);  // cede siempre: permite que corran la tarea idle y loop()
    }
  }
  #endif

  // Sin el modo de ahorro de energía el WebSocket no sufre latencia añadida.
  static void wifiNoSleep() {
  #if defined(ESP8266)
    WiFi.setSleepMode(WIFI_NONE_SLEEP);
  #else
    WiFi.setSleep(false);
  #endif
  }

  static std::string hexTooLargeJson() {
    char b[96];
    snprintf(b, sizeof b, "{\"ok\":false,\"error\":\"Archivo demasiado grande (máximo %u KiB)\"}", (unsigned)(MAX_HEX_UPLOAD / 1024));
    return b;
  }
#else
  // ================= Lógica nativa (Linux) =================
  #include "HostHttp.h"
#endif

static void logLine(const char* msg) {
  Serial.print("[PMI80] ");
  Serial.println(msg);
}

void setup() {
  Serial.begin(115200);
  delay(150);
  app::setLogger(logLine);
  app::init();
#ifdef HOST
  tape::begin();
#endif

#ifndef HOST
  // ----- ESP32 -----
#if defined(ESP8266)
  if (!LittleFS.begin()) Serial.println("[PMI80] LittleFS mount failed");
#else
  if (!LittleFS.begin(true)) Serial.println("[PMI80] LittleFS mount failed");
#endif
  tape::begin();
#if !defined(ESP8266)
  xTaskCreatePinnedToCore(emuTask, "pmi80-emu", 8192, nullptr, 1, nullptr, 1);
#endif

#ifdef PMI80_WIFI_STA
  // Modo STA: conexión al SSID de secrets.h
#if !defined(ESP8266)
  WiFi.onEvent(onWiFiEvent);
#endif
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.mode(WIFI_STA);
  wifiNoSleep();
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[PMI80] Connecting to Wi-Fi: ");
  Serial.println(WIFI_SSID);
  const uint32_t wifiStart = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - wifiStart < 20000) {
    delay(250);
    Serial.print('.');
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[PMI80] Open http://");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("[PMI80] Wi-Fi not connected yet; background reconnection remains enabled.");
  }
#else
  // Modo punto de acceso: el ESP32 crea su propia red (sin router).
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASSWORD);
  wifiNoSleep();
  Serial.print("[PMI80] Conéctate al WiFi '" AP_SSID "' y entra en: http://");
  Serial.println(WiFi.softAPIP());
  if (MDNS.begin(MDNS_HOSTNAME)) MDNS.addService("http", "tcp", 80);
#endif

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* request) {
    request->send(LittleFS, "/index.html", "text/html; charset=utf-8");
  });
  // Casete: lista, descarga, borrado y subida de bloques (pmi_<n>.bin en LittleFS).
  server.on("/info", HTTP_GET, [](AsyncWebServerRequest* request) {
    std::string body;
    int status = app::info(body);
    request->send(status, "application/json", body.c_str());
  });
  server.on("/tape", HTTP_GET, [](AsyncWebServerRequest* request) {
    std::string body;
    int status = app::tapeList(body);
    request->send(status, "application/json", body.c_str());
  });
  server.on("/tape/get", HTTP_GET, [](AsyncWebServerRequest* request) {
    std::string body;
    int status = app::tapeDownload(tapeNumber(request), body);
    if (status != 200) { request->send(status, "application/json", body.c_str()); return; }
    String data; data.concat(body.data(), body.size());       // binario: la String conserva la longitud
    request->send(200, "application/octet-stream", data);
  });
  server.on("/tape/del", HTTP_POST, [](AsyncWebServerRequest* request) {
    std::string body;
    int status = app::tapeDelete(tapeNumber(request), body);
    request->send(status, "application/json", body.c_str());
  });
  server.on("/tape/put", HTTP_POST,
    [](AsyncWebServerRequest* request) {
      auto* upload = static_cast<HexUploadContext*>(request->_tempObject);
      request->_tempObject = nullptr;
      if (!upload) {
        request->send(400, "application/json", "{\"ok\":false,\"error\":\"No se recibió el bloque\"}");
        return;
      }
      std::string body;
      int status = upload->tooLarge ? 413 : app::tapePut(tapeNumber(request), std::move(upload->content), body);
      if (upload->tooLarge) body = "{\"ok\":false,\"error\":\"Bloque demasiado grande\"}";
      delete upload;
      request->send(status, "application/json", body.c_str());
    },
    nullptr,
    [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total) {
      if (index == 0) {
        delete static_cast<HexUploadContext*>(request->_tempObject);
        request->_tempObject = new HexUploadContext();
      }
      auto* upload = static_cast<HexUploadContext*>(request->_tempObject);
      if (!upload) return;
      if (total > MAX_TAPE_UPLOAD) { upload->tooLarge = true; return; }
      if (index == 0) upload->content.reserve(total);
      if (!upload->tooLarge && len) upload->content.append((const char*)data, len);
    });
  server.on("/hex/upload", HTTP_POST,
    [](AsyncWebServerRequest* request) {
      auto* upload = static_cast<HexUploadContext*>(request->_tempObject);
      request->_tempObject = nullptr;
      if (!upload) {
        request->send(400, "application/json", "{\"ok\":false,\"error\":\"No se recibió el archivo\"}");
        return;
      }
      std::string body;
      int status = upload->tooLarge ? 413 : 0;
      if (upload->tooLarge) body = hexTooLargeJson();
      else status = app::submitHex(std::move(upload->content), body);
      delete upload;
      request->send(status, "application/json", body.c_str());
    },
    nullptr,
    [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total) {
      if (index == 0) {
        delete static_cast<HexUploadContext*>(request->_tempObject);
        request->_tempObject = new HexUploadContext();
      }
      auto* upload = static_cast<HexUploadContext*>(request->_tempObject);
      if (!upload) return;
      if (total > MAX_HEX_UPLOAD) { upload->tooLarge = true; return; }
      if (index == 0) upload->content.reserve(total);
      if (!upload->tooLarge && len) upload->content.append((const char*)data, len);
    });
  server.onNotFound([](AsyncWebServerRequest* request) {
    request->send(404, "text/plain", "Not found");
  });
  server.begin();
#else
  // ----- PC (Linux): no hay Wi-Fi, el servidor escucha en localhost -----
  if (hostHttpBegin(HOST_HTTP_PORT, "data")) {
    Serial.println("[PMI80] Servidor emulado listo. Entra en: http://localhost:8080");
    Serial.print("[PMI80] Interfaz web servida desde: ");
    Serial.println(hostHttpRoot());
  } else
    Serial.println("[PMI80] No se pudo abrir el puerto HTTP");
#endif
}

void loop() {
#ifdef HOST
  // Sin FreeRTOS: la CPU y el servidor comparten hilo.
  app::pump(micros());
  hostHttpPoll();
  // Sin WebSocket no hay aviso de desconexión: si la interfaz deja de sondear
  // (pestaña cerrada) con una tecla pulsada, se sueltan todas las teclas.
  if (hostHttpIdleMs() > 2000) pmi80::releaseAllKeys();
  delay(1);
#else
  // ESP32: la CPU corre en emuTask() y loop() solo hace el mantenimiento de red.
  // ESP8266: un único núcleo, así que la CPU se ejecuta aquí en trozos cortos; al volver de
  // loop() el sistema atiende el Wi-Fi.
  const uint32_t now = millis();
#if defined(ESP8266)
  app::pump(micros());
  MDNS.update();
#endif

#ifdef PMI80_WIFI_STA
  // mDNS tras cada asociación Wi-Fi y reintento acotado de conexión.
#if defined(ESP8266)
  if (WiFi.status() == WL_CONNECTED) {
    if (!mdnsStarted) {
      mdnsStarted = MDNS.begin(MDNS_HOSTNAME);
      if (mdnsStarted) MDNS.addService("http", "tcp", 80);
    }
  } else mdnsStarted = false;
#else
  if (mdnsPending && WiFi.status() == WL_CONNECTED) {
    mdnsPending = false;
    if (mdnsStarted) MDNS.end();
    mdnsStarted = MDNS.begin(MDNS_HOSTNAME);
    if (mdnsStarted) MDNS.addService("http", "tcp", 80);
  }
#endif
  if (WiFi.status() != WL_CONNECTED && now - lastWiFiRetryMs >= 10000) {
    lastWiFiRetryMs = now;
    Serial.println("[PMI80] Wi-Fi retry...");
    WiFi.reconnect();
  }
#endif

  // Si se pierde el último cliente con una tecla pulsada, se sueltan todas
  // (si no, la matriz de teclado quedaría "pulsada" para siempre).
  if (ws.count()) hadClients = true;
  else if (hadClients) { hadClients = false; pmi80::releaseAllKeys(); }

  // Difusión del display cuando cambia (máx. 10 Hz) y, como latido, cada
  // DISPLAY_HEARTBEAT_MS. Se omite si la cola de algún cliente está llena;
  // si no, AsyncWebSocket lo desconecta.
  static char lastBroadcast[app::DISPLAY_JSON_MAX] = {0};
  if (now - lastDisplayMs >= 100) {
    lastDisplayMs = now;
    char json[app::DISPLAY_JSON_MAX];
    const int n = app::displayJson(json, sizeof(json));
    const bool changed = n > 0 && strcmp(json, lastBroadcast) != 0;
    const bool heartbeatDue = (now - lastSendMs) >= DISPLAY_HEARTBEAT_MS;
    if ((changed || heartbeatDue) && n > 0 && ws.count() && ws.availableForWriteAll()) {
      ws.textAll(json);
      memcpy(lastBroadcast, json, (size_t)n + 1);
      lastSendMs = now;
    }
  }

  if (now - lastCleanupMs >= 1000) {
    lastCleanupMs = now;
    ws.cleanupClients();
  }

#ifdef PMI80_STATS
  // Diagnóstico por el puerto serie cada 5 s (entorno d1_mini): memoria libre y velocidad real de la CPU.
  {
    static uint32_t lastStatMs = 0, lastCycles = 0, lastLoopUs = 0, maxGapUs = 0;
    const uint32_t nowUs = micros();
    if (lastLoopUs) { const uint32_t gap = nowUs - lastLoopUs; if (gap > maxGapUs) maxGapUs = gap; }
    lastLoopUs = nowUs;
    if (!lastStatMs) { lastStatMs = now; lastCycles = pmi80::cycles(); }
    else if (now - lastStatMs >= 5000) {
      const uint32_t c = pmi80::cycles(), dt = now - lastStatMs;
#if defined(ESP8266)
      const uint32_t block = ESP.getMaxFreeBlockSize();
#else
      const uint32_t block = ESP.getMaxAllocHeap();
#endif
      Serial.printf("[PMI80] heap libre %u B (bloque mayor %u B) | CPU %u kHz (objetivo %d) | pausa max. de loop %u us | clientes WS %u\n",
                    (unsigned)ESP.getFreeHeap(), (unsigned)block, (unsigned)((c - lastCycles) / dt), PMI80_CLOCK_KHZ,
                    (unsigned)maxGapUs, (unsigned)ws.count());
      lastStatMs = now; lastCycles = c; maxGapUs = 0;
    }
  }
#endif

#if !defined(ESP8266)
  delay(5);
#endif
#endif
}

#ifdef HOST
// Sin framework Arduino no hay main(): lo aportamos aquí.
int main() {
  setup();
  for (;;) loop();
}
#endif
