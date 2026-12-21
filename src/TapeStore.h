// Casete del PMI-80A: bloques de hasta 256 bytes numerados 0..255, guardados como pmi_<n>.bin
// (LittleFS en el ESP32, carpeta tape/ en el PC). Compatible con los ficheros del emulador original.
// Es seguro llamarlo desde la tarea de emulación y desde las de red.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace tape {

void begin();                                            // indexa los bloques existentes (tras montar LittleFS)
bool save(uint8_t n, const uint8_t* data, size_t len);   // crea o reemplaza el bloque
int  load(uint8_t n, uint8_t* dst, size_t maxLen);       // bytes leídos; -1 si no existe o no cabe
bool remove(uint8_t n);
bool read(uint8_t n, std::string& out);                  // contenido completo (descarga desde la web)
void setLast(const char* msg);                           // último aviso para la interfaz (sin comillas)
uint32_t revision();                                     // cambia con cada alta, baja o aviso
std::string listJson();                                  // {"rev":N,"last":"...","blocks":[{"n":5,"size":200}]}

}  // namespace tape
