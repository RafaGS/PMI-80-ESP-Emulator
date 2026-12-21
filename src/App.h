// Lógica común a ESP32 y PC: reparto de tiempo de la CPU, carga HEX, casete y JSON del
// display. No depende de Arduino; el transporte (WebSocket, HTTP) vive en main.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string>

namespace app {

void init();
void setLogger(void (*fn)(const char*));   // mensajes de diagnóstico (opcional)

// Una iteración de la emulación. nowUs = micros(). En el ESP32 la llama la tarea
// del core 1; en el PC, loop().
void pump(uint32_t nowUs);

// {"d":[b0..b8],"p":[salidaPA,salidaPB,bitsEntrada],"r":revisiónDelCasete}; devuelve la longitud escrita.
// Hacen falta al menos DISPLAY_JSON_MAX bytes.
constexpr size_t DISPLAY_JSON_MAX = 128;
int displayJson(char* buf, size_t size);

// Valida el HEX y lo deja a la espera de que pump() lo aplique. Devuelve el
// código HTTP y deja en body el JSON de respuesta.
int submitHex(std::string&& content, std::string& body);

// {"model":"PMI-80A"} o {"model":"PMI-80"}: el modelo elegido en config.h (según la ROM). La web lo usa en el título.
int info(std::string& body);

// Casete: bloques que graba y lee el monitor (teclas S y L). Todas devuelven el código HTTP.
int tapeList(std::string& body);                                   // JSON con la lista y el último aviso
int tapeDownload(int n, std::string& body);                        // contenido binario del bloque
int tapePut(int n, std::string&& data, std::string& body);         // sube un bloque (.bin)
int tapeDelete(int n, std::string& body);

}  // namespace app
