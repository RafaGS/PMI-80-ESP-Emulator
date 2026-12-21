#include "App.h"
#include "PMI80Core.h"
#include "IntelHex.h"
#include "TapeStore.h"
#include "config.h"
#if !defined(ESP8266)
#include <atomic>
#endif
#include <stdio.h>

namespace app {

namespace {

// Máxima "deuda" de ciclos recuperable tras quedarse sin CPU (50 ms). El
// presupuesto se mide en microsegundos x kHz (= estados T x 1000).
constexpr int64_t MAX_LAG_BUDGET = 50000LL * PMI80_CLOCK_KHZ;

// HEX ya validado a la espera de aplicarse (nullptr = ninguno). Lo escribe la
// tarea de red y lo consume pump(); la CPU solo se toca desde pump().
#if defined(ESP8266)
// Un solo hilo (loop() y los callbacks de red no se solapan): basta un puntero normal.
struct PendingHex {
  std::string* p = nullptr;
  std::string* exchange(std::string* v) { std::string* o = p; p = v; return o; }
  bool compare_exchange_strong(std::string*& expected, std::string* desired) {
    if (p == expected) { p = desired; return true; }
    expected = p; return false;
  }
};
PendingHex pendingHex;
#else
std::atomic<std::string*> pendingHex{nullptr};
#endif

void (*logFn)(const char*) = nullptr;
bool     started = false;
uint32_t lastUs = 0;
int64_t  budget = 0;

void logMsg(const char* m) { if (logFn) logFn(m); }

void applyPendingHex() {
  std::string* job = pendingHex.exchange(nullptr);
  if (!job) return;
  HexResult res;
  const bool ok = intelHexProcess(job->c_str(), job->size(), true, res);
  delete job;
  char msg[120];
  if (ok) snprintf(msg, sizeof msg, "Intel HEX loaded: %u data bytes, %u records, first address %04X",
                   (unsigned)res.bytes, (unsigned)res.records, (unsigned)res.firstAddr);
  else    snprintf(msg, sizeof msg, "HEX apply failed: %s", res.error);
  logMsg(msg);
}

}  // namespace

void init() {
  pmi80::init();
  started = false;
  budget = 0;
}

void setLogger(void (*fn)(const char*)) { logFn = fn; }

void pump(uint32_t nowUs) {
  pmi80::pollReset();
  applyPendingHex();

  if (!started) { started = true; lastUs = nowUs; }
  budget += (int64_t)(uint32_t)(nowUs - lastUs) * PMI80_CLOCK_KHZ;
  lastUs = nowUs;
  if (budget > MAX_LAG_BUDGET) budget = MAX_LAG_BUDGET;

  for (int i = 0; i < 2000 && budget > 0; ++i) {
    const int t = pmi80::step();
    if (t <= 0) { budget = 0; break; }       // RE pulsado: CPU parada
    budget -= (int64_t)t * 1000;
  }
}

int displayJson(char* buf, size_t size) {
  uint8_t d[pmi80::NDIG], oa, ob, bits;
  pmi80::display(d);
  pmi80::ports(oa, ob, bits);
  return snprintf(buf, size, "{\"d\":[%u,%u,%u,%u,%u,%u,%u,%u,%u],\"p\":[%u,%u,%u],\"r\":%u}",
                  d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7], d[8],
                  oa, ob, bits, (unsigned)tape::revision());
}

int submitHex(std::string&& content, std::string& body) {
  if (content.size() > MAX_HEX_UPLOAD) {
    char b[96];
    snprintf(b, sizeof b, "{\"ok\":false,\"error\":\"Archivo demasiado grande (máximo %u KiB)\"}", (unsigned)(MAX_HEX_UPLOAD / 1024));
    body = b;
    return 413;
  }
  HexResult res;
  // Se valida aquí (barato, sin tocar la CPU); se aplica luego en pump().
  if (!intelHexProcess(content.c_str(), content.size(), false, res)) {
    char msg[120]; snprintf(msg, sizeof msg, "HEX rejected: %s", res.error); logMsg(msg);
    body = std::string("{\"ok\":false,\"error\":\"") + res.error + "\"}";
    return 400;
  }
  std::string* job = new std::string(std::move(content));
  std::string* expected = nullptr;
  if (!pendingHex.compare_exchange_strong(expected, job)) {
    delete job;
    body = "{\"ok\":false,\"error\":\"Hay otra carga HEX en curso; inténtalo de nuevo\"}";
    return 409;
  }
  char buf[220];
  snprintf(buf, sizeof buf,
           "{\"ok\":true,\"bytes\":%u,\"records\":%u,\"start\":\"%04X\","
           "\"message\":\"HEX cargado. Pulsa EX, teclea la dirección y pulsa =.\"}",
           (unsigned)res.bytes, (unsigned)res.records, (unsigned)res.firstAddr);
  body = buf;
  return 200;
}

int info(std::string& body) {
  body = "{\"model\":\"" PMI80_MODEL "\"}";
  return 200;
}

// ---------------------------------------------------------------- casete

static const char* BAD_N = "{\"ok\":false,\"error\":\"Número de bloque no válido (0-255)\"}";

int tapeList(std::string& body) { body = tape::listJson(); return 200; }

int tapeDownload(int n, std::string& body) {
  if (n < 0 || n > 255) { body = BAD_N; return 400; }
  if (!tape::read((uint8_t)n, body)) { body = "{\"ok\":false,\"error\":\"El bloque no existe\"}"; return 404; }
  return 200;
}

int tapePut(int n, std::string&& data, std::string& body) {
  if (n < 0 || n > 255) { body = BAD_N; return 400; }
  if (data.empty() || data.size() > MAX_TAPE_UPLOAD) {
    body = "{\"ok\":false,\"error\":\"Tamaño de bloque no válido\"}";
    return 413;
  }
  if (!tape::save((uint8_t)n, (const uint8_t*)data.data(), data.size())) {
    body = "{\"ok\":false,\"error\":\"No se pudo escribir el bloque\"}";
    return 500;
  }
  char msg[64]; snprintf(msg, sizeof msg, "Bloque %d subido (%u bytes)", n, (unsigned)data.size());
  tape::setLast(msg);
  body = "{\"ok\":true}";
  return 200;
}

int tapeDelete(int n, std::string& body) {
  if (n < 0 || n > 255) { body = BAD_N; return 400; }
  if (!tape::remove((uint8_t)n)) { body = "{\"ok\":false,\"error\":\"El bloque no existe\"}"; return 404; }
  char msg[48]; snprintf(msg, sizeof msg, "Bloque %d borrado", n);
  tape::setLast(msg);
  body = "{\"ok\":true}";
  return 200;
}

}  // namespace app
