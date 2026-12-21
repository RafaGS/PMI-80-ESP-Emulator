// Placa Tesla PMI-80A: CPU 8080, ROM monitor de 1 KB, RAM, 8255 n.º 1 (display y teclado),
// 8255 n.º 2 (PA y PB) y "casete" emulado con trampas OUT 5Ah / OUT ADh.
// Comportamiento tomado del emulador PMI80A de Stan Pechal (FabGL).
#pragma once
#include <stdint.h>
#include <stddef.h>

namespace pmi80 {

constexpr uint16_t ROM_SIZE = 0x0400;                 // monitor 0000h-03FFh
constexpr uint16_t RAM_SIZE = 0x2000;                 // RAM 0400h-1FFFh (el original la repite por encima de 2000h)
constexpr int      NDIG = 9;                          // dígitos del display (el 0 es el de la izquierda)

// Variables del monitor en RAM: dirección actual y número de bloque del casete
constexpr uint16_t MON_ADR  = 0x1FF8;                 // 16 bits little-endian
constexpr uint16_t MON_TAPE = 0x1FFA;

void init();                    // pone la placa en estado de encendido
int  step();                    // ejecuta una instrucción; devuelve estados T (0 si RE está pulsado)

uint8_t read(uint16_t addr);
void    write(uint16_t addr, uint8_t value);

// Cargador (Intel HEX): solo RAM; la ROM no se puede escribir.
bool    isLoadable(uint16_t addr);
void    loadByte(uint16_t addr, uint8_t value);

// Display: patrón a..g en bit0..bit6, 1 = encendido. Con la persistencia de 50 ms del original
// (en estados T emulados: si la CPU se para, el display se congela).
void display(uint8_t out[NDIG]);

// Teclado. Nombres: "0".."9","a".."f","ex","r","br","m","l","s","eq" (=), "reset" (RE), "int" (I).
// RE detiene la CPU mientras está pulsada y arranca desde 0000h al soltarla; I pide RST 7.
// Devuelve false si el nombre no existe. Un único escritor (tarea de red).
bool setKey(const char* name, bool pressed);
void releaseAllKeys();

// 8255 n.º 2 (PA/PB): valores de los interruptores de entrada y estado de los puertos.
void setInput(char port /* 'a' o 'b' */, uint8_t value);
void ports(uint8_t& outA, uint8_t& outB, uint8_t& inputBits);   // inputBits: bit0 = PA entrada, bit1 = PB entrada

// Para la tarea de emulación: aplica un RESET o una interrupción pendientes.
void pollReset();

uint32_t cycles();             // estados T ejecutados (envuelve a los 2^32); sirve para medir la velocidad real
uint16_t cpuPC();
uint8_t  cpuInte();             // depuración: flip-flop de interrupciones

}  // namespace pmi80
