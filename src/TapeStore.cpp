#include "TapeStore.h"
#if defined(ESP8266)
// Un solo hilo: sin exclusión mutua ni atómicos.
struct NoMutex {};
struct NoLock { explicit NoLock(NoMutex&) {} };
typedef NoMutex Mutex;
typedef NoLock  Guard;
typedef volatile uint32_t Rev;
#else
#include <atomic>
#include <mutex>
typedef std::mutex Mutex;
typedef std::lock_guard<std::mutex> Guard;
typedef std::atomic<uint32_t> Rev;
#endif
#include <stdio.h>
#include <string.h>

// HOST (-DHOST, entorno native) = Linux con ficheros en tape/; sin HOST = ESP32 con LittleFS.
// Las pruebas con g++ a secas (sin -DHOST ni Arduino) también usan la variante de ficheros.
#if defined(HOST) || !defined(ARDUINO)
  #define PMI80_POSIX_FS 1
  #include <sys/stat.h>
#else
  #include <LittleFS.h>
#endif

namespace tape {
namespace {

constexpr int NONE = -1;
Mutex               mtx;
int                 sizes[256];            // tamaño del bloque o NONE
Rev                 rev{0};
char                lastMsg[96] = "";

void path(uint8_t n, char* out, size_t sz) {
#ifndef PMI80_POSIX_FS
  snprintf(out, sz, "/pmi_%u.bin", n);
#else
  snprintf(out, sz, "tape/pmi_%u.bin", n);
#endif
}

int fsSize(uint8_t n) {
  char p[40]; path(n, p, sizeof p);
#ifndef PMI80_POSIX_FS
  if (!LittleFS.exists(p)) return NONE;
  File f = LittleFS.open(p, "r");
  if (!f) return NONE;
  int s = (int)f.size(); f.close(); return s;
#else
  struct stat st;
  return stat(p, &st) == 0 ? (int)st.st_size : NONE;
#endif
}

bool fsWrite(uint8_t n, const uint8_t* d, size_t len) {
  char p[40]; path(n, p, sizeof p);
#ifndef PMI80_POSIX_FS
  File f = LittleFS.open(p, "w");
  if (!f) return false;
  size_t w = f.write(d, len); f.close();
  return w == len;
#else
  FILE* f = fopen(p, "wb");
  if (!f) return false;
  size_t w = fwrite(d, 1, len, f); fclose(f);
  return w == len;
#endif
}

int fsRead(uint8_t n, uint8_t* dst, size_t maxLen) {
  char p[40]; path(n, p, sizeof p);
#ifndef PMI80_POSIX_FS
  File f = LittleFS.open(p, "r");
  if (!f) return -1;
  size_t s = f.size();
  if (s > maxLen) { f.close(); return -1; }
  int got = (int)f.read(dst, s); f.close(); return got;
#else
  FILE* f = fopen(p, "rb");
  if (!f) return -1;
  size_t got = fread(dst, 1, maxLen + 1, f); fclose(f);
  return got > maxLen ? -1 : (int)got;
#endif
}

void fsRemove(uint8_t n) {
  char p[40]; path(n, p, sizeof p);
#ifndef PMI80_POSIX_FS
  LittleFS.remove(p);
#else
  ::remove(p);
#endif
}

}  // namespace

void begin() {
  Guard l(mtx);
#ifdef PMI80_POSIX_FS
  mkdir("tape", 0755);
#endif
  for (int n = 0; n < 256; ++n) sizes[n] = fsSize((uint8_t)n);
  ++rev;
}

bool save(uint8_t n, const uint8_t* data, size_t len) {
  Guard l(mtx);
  if (!fsWrite(n, data, len)) return false;
  sizes[n] = (int)len; ++rev;
  return true;
}

int load(uint8_t n, uint8_t* dst, size_t maxLen) {
  Guard l(mtx);
  return sizes[n] == NONE ? -1 : fsRead(n, dst, maxLen);
}

bool remove(uint8_t n) {
  Guard l(mtx);
  if (sizes[n] == NONE) return false;
  fsRemove(n); sizes[n] = NONE; ++rev;
  return true;
}

bool read(uint8_t n, std::string& out) {
  Guard l(mtx);
  if (sizes[n] == NONE) return false;
  out.resize((size_t)sizes[n]);
  return fsRead(n, (uint8_t*)&out[0], out.size()) == sizes[n];
}

void setLast(const char* msg) {
  Guard l(mtx);
  snprintf(lastMsg, sizeof lastMsg, "%s", msg);
  ++rev;
}

uint32_t revision() { return (uint32_t)rev; }

std::string listJson() {
  Guard l(mtx);
  char buf[160];
  snprintf(buf, sizeof buf, "{\"rev\":%u,\"last\":\"%s\",\"blocks\":[", (unsigned)(uint32_t)rev, lastMsg);
  std::string s = buf;
  bool first = true;
  for (int n = 0; n < 256; ++n) {
    if (sizes[n] == NONE) continue;
    snprintf(buf, sizeof buf, "%s{\"n\":%d,\"size\":%d}", first ? "" : ",", n, sizes[n]);
    s += buf; first = false;
  }
  return s + "]}";
}

}  // namespace tape
