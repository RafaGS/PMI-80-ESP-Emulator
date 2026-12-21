#include "PMI80Core.h"
#include "I8080.h"
#include "TapeStore.h"
#include "config.h"
#if defined(PMI80_ROM_80)
#include "pmi80rom_80.h"
#else
#include "pmi80rom.h"
#endif
#include <stdio.h>
#include <string.h>
#include <strings.h>

namespace pmi80 {

static I8080   cpu;
static uint8_t ram[RAM_SIZE];

// 50 ms de persistencia en estados T (1100 por ms), medidos con el reloj de la propia CPU.
static constexpr uint32_t GLOW_TICKS = 50u * 1100u;
static volatile uint32_t clk = 0;
static uint8_t  pat[NDIG];
static uint32_t stamp[NDIG];
static bool     lit[NDIG];
static int      cathode = 0;

// Matriz del teclado: fila = cátodo activo; el puerto PC devuelve el valor de la tecla pulsada.
static volatile uint8_t rows[NDIG];
static volatile bool    down[25];
static volatile bool    resetHeld = false, resetPending = false, intRequest = false;

// 8255 n.º 2
static uint8_t outA = 0, outB = 0, inA = 0xFF, inB = 0xFF;
static bool    dirAIn = true, dirBIn = true;

// ---------------------------------------------------------------- bus

uint8_t read(uint16_t a) {
  if (a < ROM_SIZE) return pgm_read_byte(&pmi80rom[a]);
  return ram[a & (RAM_SIZE - 1)];
}

void write(uint16_t a, uint8_t v) { ram[a & (RAM_SIZE - 1)] = v; }

bool isLoadable(uint16_t a) { return a >= ROM_SIZE && a < RAM_SIZE; }
void loadByte(uint16_t a, uint8_t v) { if (isLoadable(a)) ram[a] = v; }

void display(uint8_t out[NDIG]) {
  const uint32_t now = clk;
  for (int i = 0; i < NDIG; ++i) out[i] = (lit[i] && (uint32_t)(now - stamp[i]) < GLOW_TICKS) ? pat[i] : 0;
}

// ---------------------------------------------------------------- casete (trampas de la ROM)
// El monitor graba desde ADR hasta el final de su página de 256 bytes (bloque = MON_TAPE).
// 0386h = fin correcto del monitor, 0197h = mensaje de error.

static void tapeSave() {
  const unsigned adr = ram[MON_ADR + 1] << 8 | ram[MON_ADR];
  const uint8_t  n = ram[MON_TAPE];
  bool ok = false;
  char msg[64];
  if (adr < RAM_SIZE) {
    unsigned len = ((~ram[MON_ADR]) & 0xFF) + 1;
    if (adr + len > RAM_SIZE) len = RAM_SIZE - adr;
    ok = tape::save(n, ram + adr, len);
    if (ok) snprintf(msg, sizeof msg, "Bloque %u guardado (%u bytes desde %04X)", n, len, adr);
  }
  if (!ok) snprintf(msg, sizeof msg, "Casete: no se pudo guardar el bloque %u", n);
  tape::setLast(msg);
  cpu.pc = ok ? 0x0386 : 0x0197;
}

static void tapeLoad() {
  const unsigned adr = ram[MON_ADR + 1] << 8 | ram[MON_ADR];
  const uint8_t  n = ram[MON_TAPE];
  int got = -1;
  char msg[64];
  if (adr < RAM_SIZE) got = tape::load(n, ram + adr, RAM_SIZE - adr);
  if (got >= 0) snprintf(msg, sizeof msg, "Bloque %u cargado (%d bytes en %04X)", n, got, adr);
  else          snprintf(msg, sizeof msg, "Casete: el bloque %u no existe o no cabe", n);
  tape::setLast(msg);
  cpu.pc = got >= 0 ? 0x0386 : 0x0197;
}

// ---------------------------------------------------------------- E/S

static uint8_t portIn(uint8_t port) {
  switch (port) {
    case 0xFA: return cathode < NDIG ? rows[cathode] : 0x7F;   // 8255 n.º 1, PC: teclado
    case 0xF4: return dirAIn ? inA : outA;                     // 8255 n.º 2, PA
    case 0xF5: return dirBIn ? inB : outB;                     // 8255 n.º 2, PB
    default:   return 0xFF;                                    // bus sin dispositivo
  }
}

static void portOut(uint8_t port, uint8_t v) {
  switch (port) {
    case 0x5A: tapeSave(); break;
    case 0xAD: tapeLoad(); break;
    case 0xF8:                                  // 8255 n.º 1, PA: segmentos (activos en bajo)
      if (cathode < NDIG && (v & 0x7F) != 0x7F) { pat[cathode] = (~v) & 0x7F; stamp[cathode] = clk; lit[cathode] = true; }
      break;
    case 0xFA: cathode = (~v) & 0x0F; break;    // 8255 n.º 1, PC: cátodo activo
    case 0xF4: outA = v; break;
    case 0xF5: outB = v; break;
    case 0xF7:                                  // 8255 n.º 2: palabra de control (modo 0)
      if (v & 0x80) { dirAIn = v & 0x10; dirBIn = v & 0x02; outA = outB = 0; }
      break;
    default: break;
  }
}

// ---------------------------------------------------------------- placa

void init() {
  memset(ram, 0, sizeof ram);
  memset(pat, 0, sizeof pat); memset(stamp, 0, sizeof stamp); memset(lit, 0, sizeof lit);
  for (int i = 0; i < NDIG; ++i) rows[i] = 0x7F;
  for (int i = 0; i < 25; ++i) down[i] = false;
  resetHeld = resetPending = intRequest = false;
  outA = outB = 0; inA = inB = 0xFF; dirAIn = dirBIn = true;
  clk = 0; cathode = 0;
  cpu.rd = read; cpu.wr = write; cpu.in = portIn; cpu.out = portOut;
  cpu.reset();
}

int step() {
  if (resetHeld) return 0;
#if defined(PMI80_ROM_80)
  // ROM original sin trampas OUT: el casete se intercepta al llegar la CPU al inicio de sus rutinas
  // (las mismas direcciones que en el PMI-80A, 0368h = SAVE y 03ABh = LOAD), con el mismo estado.
  if (cpu.pc == 0x0368) tapeSave();
  else if (cpu.pc == 0x03AB) tapeLoad();
#endif
  const int t = cpu.step();
  clk = clk + (uint32_t)t;
  return t;
}

void pollReset() {
  if (resetPending) { resetPending = false; cpu.reset(); }
  if (intRequest)   { intRequest = false; cpu.interrupt(7); }
}

uint32_t cycles() { return clk; }
uint16_t cpuPC() { return cpu.pc; }
uint8_t  cpuInte() { return cpu.inte; }

// ---------------------------------------------------------------- teclado

struct KeyDef { const char* name; int8_t row; uint8_t mask; };
static const KeyDef KEYS[25] = {
  {"reset",-1,0}, {"int",-2,0},   {"ex",3,0x3F}, {"r",3,0x5F},  {"br",4,0x6F},
  {"c",5,0x3F},   {"d",4,0x3F},   {"e",5,0x5F},  {"f",4,0x5F},  {"m",5,0x6F},
  {"8",2,0x3F},   {"9",6,0x3F},   {"a",2,0x5F},  {"b",6,0x5F},  {"l",2,0x6F},
  {"4",1,0x3F},   {"5",7,0x3F},   {"6",1,0x5F},  {"7",7,0x5F},  {"s",1,0x6F},
  {"0",0,0x3F},   {"1",8,0x3F},   {"2",0,0x5F},  {"3",8,0x5F},  {"eq",8,0x6F},
};

static void rescan() {
  uint8_t r[NDIG];
  for (int i = 0; i < NDIG; ++i) r[i] = 0x7F;
  for (int i = 0; i < 25; ++i) if (down[i] && KEYS[i].row >= 0) r[KEYS[i].row] &= KEYS[i].mask;
  for (int i = 0; i < NDIG; ++i) rows[i] = r[i];
}

bool setKey(const char* name, bool pressed) {
  for (int i = 0; i < 25; ++i) {
    if (strcasecmp(name, KEYS[i].name)) continue;
    const bool was = down[i];
    down[i] = pressed;
    if (KEYS[i].row == -1) {                       // RE: parada mientras está pulsada
      if (pressed) resetHeld = true;
      else if (resetHeld) { resetHeld = false; resetPending = true; }
    } else if (KEYS[i].row == -2) {                // I: flanco de subida
      if (pressed && !was) intRequest = true;
    } else rescan();
    return true;
  }
  return false;
}

void releaseAllKeys() {
  for (int i = 0; i < 25; ++i) down[i] = false;
  rescan();
  if (resetHeld) { resetHeld = false; resetPending = true; }
}


void setInput(char port, uint8_t v) { if (port == 'a') inA = v; else if (port == 'b') inB = v; }

void ports(uint8_t& oa, uint8_t& ob, uint8_t& bits) {
  oa = outA; ob = outB; bits = (dirAIn ? 1 : 0) | (dirBIn ? 2 : 0);
}

}  // namespace pmi80
