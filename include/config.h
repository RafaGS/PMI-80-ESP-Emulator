// Configuración común (ESP32 y PC).
#pragma once

// Reloj emulado de la CPU en kHz: el emulador PMI80A original ejecuta 1100 estados T por milisegundo.
#ifndef PMI80_CLOCK_KHZ
#define PMI80_CLOCK_KHZ 1100
#endif

// ROM del monitor. Política por defecto: PMI-80 original (pmi80rom_80.h) en el ESP8266 y
// PMI-80A (pmi80rom.h) en el resto. Con FORCE se fuerza una u otra, en cualquier plataforma:
//     build_flags = -DFORCE=80      (ROM PMI-80)
//     build_flags = -DFORCE=80A     (ROM PMI-80A)
// El valor va SIN comillas. Cualquier otro valor da un error de compilación. Si FORCE no se define, rige la política por defecto.
#define PMI80_FORCE_CAT_(a, b) a##b
#define PMI80_FORCE_CAT(a, b)  PMI80_FORCE_CAT_(a, b)
#define PMI80_FORCE_80   1
#define PMI80_FORCE_80A  2

#if defined(FORCE)
  #if PMI80_FORCE_CAT(PMI80_FORCE_, FORCE) == 1
    #define PMI80_ROM_80
  #elif PMI80_FORCE_CAT(PMI80_FORCE_, FORCE) == 2
    #define PMI80_ROM_80A
  #else
    #error "FORCE debe valer 80 o 80A (sin comillas), p. ej. -DFORCE=80A"
  #endif
#elif !defined(PMI80_ROM_80) && !defined(PMI80_ROM_80A)
  #if defined(ESP8266)
    #define PMI80_ROM_80
  #else
    #define PMI80_ROM_80A
  #endif
#endif
#if defined(PMI80_ROM_80) && defined(PMI80_ROM_80A)
  #error "Solo una ROM: no definas a la vez PMI80_ROM_80 y PMI80_ROM_80A"
#endif

// Nombre del modelo que muestra la web (sale de la ROM elegida).
#if defined(PMI80_ROM_80)
#define PMI80_MODEL "PMI-80"
#else
#define PMI80_MODEL "PMI-80A"
#endif

// Punto de acceso Wi-Fi que crea el ESP32 (la contraseña debe tener 8 caracteres o más).
#define AP_SSID      "PMI80"
#define AP_PASSWORD  "pmi80pmi"

// Nombre mDNS en el ESP32: http://pmi80.local
#define MDNS_HOSTNAME "pmi80"

// Puerto del servidor HTTP en el PC (-DHOST): http://localhost:8080
#define HOST_HTTP_PORT 8080

// Límites de subida. El ESP8266 solo tiene unos 40 KB de heap libres, así que usa límites menores.
//  - MAX_HEX_UPLOAD: archivo Intel HEX (un HEX que llene toda la RAM ocupa unos 19 KB de texto).
//  - MAX_TAPE_UPLOAD: bloque de casete subido desde la web (el monitor graba como mucho 256 bytes).
#if defined(ESP8266)
#define MAX_HEX_UPLOAD  16384
#define MAX_TAPE_UPLOAD 2048
#else
#define MAX_HEX_UPLOAD  32768
#define MAX_TAPE_UPLOAD 8192
#endif
